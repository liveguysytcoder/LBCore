#include <cstdlib>
#include "NetherNetServer.h"
#include "Identity.h"
#include "HttpSignaling.h"
#include "Config.h"
#include <rtc/rtc.hpp>
#include "../Platform.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>

using namespace std;

namespace nethernet {

// ---------------------------------------------------------------------------
// Wire framing (Mojang NetherNet guide, "Data channels" / message layout):
// every game message is cut into segments of at most kMaxSegmentBytes. Each
// segment starts with ONE byte = the number of segments still to come after
// this one, so the last segment of a message has 0. The receiver concatenates
// payloads until it sees 0. (Observed: a ~588 KB Login arrives as ~59 segments
// of ~10,000 bytes.)
// ---------------------------------------------------------------------------
static const size_t kMaxSegmentBytes = 10000;               // header byte included
static const size_t kMaxSegmentPayload = kMaxSegmentBytes - 1;
static const size_t kMaxSegments = 256;                     // header is 1 byte: 255..0
static const size_t kMaxMessageBytes = 8 * 1024 * 1024;     // sanity cap on reassembly
static const auto kHandshakeTimeout = chrono::seconds(30);

static const char* kReliableLabel = "ReliableDataChannel";

struct Peer {
    uint32_t connId = 0;
    uint32_t ip = 0;  // network order
    shared_ptr<rtc::PeerConnection> pc;
    shared_ptr<rtc::DataChannel> reliable;
    shared_ptr<rtc::DataChannel> unreliable;
    vector<uint8_t> reliableBuf, unreliableBuf;  // reassembly state
    mutex bufMutex;
    atomic<bool> opened{false};
    atomic<bool> closedReported{false};
    chrono::steady_clock::time_point created = chrono::steady_clock::now();
};

// ---- event queue ----
static mutex g_qMutex;
static condition_variable g_qCv;
static deque<NetEvent> g_queue;

static void pushEvent(NetEvent&& ev) {
    {
        lock_guard<mutex> lock(g_qMutex);
        g_queue.push_back(std::move(ev));
    }
    g_qCv.notify_one();
}

bool popNetEvent(NetEvent& ev, int timeoutMs) {
    unique_lock<mutex> lock(g_qMutex);
    if (!g_qCv.wait_for(lock, chrono::milliseconds(timeoutMs), [] { return !g_queue.empty(); }))
        return false;
    ev = std::move(g_queue.front());
    g_queue.pop_front();
    return true;
}

// ---- peer registry ----
static mutex g_peersMutex;
static map<uint32_t, shared_ptr<Peer>> g_peers;
static uint32_t g_nextConnId = 0;
static atomic<bool> g_running{false};

static shared_ptr<Peer> findPeer(uint32_t connId) {
    lock_guard<mutex> lock(g_peersMutex);
    auto it = g_peers.find(connId);
    return it == g_peers.end() ? nullptr : it->second;
}

// The connection id travels in a 16-bit sockaddr port, so ids are 1..65535.
static uint32_t allocConnId() {  // caller holds g_peersMutex
    for (int i = 0; i < 65535; i++) {
        g_nextConnId = (g_nextConnId % 65535) + 1;
        if (!g_peers.count(g_nextConnId)) return g_nextConnId;
    }
    return 0;
}

sockaddr_in connIdToAddr(uint32_t connId, uint32_t ipNetworkOrder) {
    sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ipNetworkOrder;
    a.sin_port = htons((uint16_t)connId);
    return a;
}
uint32_t addrToConnId(const sockaddr_in& addr) { return ntohs(addr.sin_port); }
uint32_t connIdToIp(uint32_t connId) {
    auto p = findPeer(connId);
    return p ? p->ip : 0;
}

static void reportClosed(uint32_t connId) {
    auto p = findPeer(connId);
    if (!p || p->closedReported.exchange(true)) return;
    NetEvent ev;
    ev.type = NetEvent::Close;
    ev.connId = connId;
    pushEvent(std::move(ev));
}

// ---- receiving: reassemble segments into whole messages ----
static void onSegment(const weak_ptr<Peer>& weak, bool reliable, const rtc::binary& msg) {
    auto peer = weak.lock();
    if (!peer || msg.empty()) return;

    vector<uint8_t> complete;
    {
        lock_guard<mutex> lock(peer->bufMutex);
        vector<uint8_t>& buf = reliable ? peer->reliableBuf : peer->unreliableBuf;
        uint8_t remaining = static_cast<uint8_t>(msg[0]);
        buf.insert(buf.end(), reinterpret_cast<const uint8_t*>(msg.data()) + 1,
                   reinterpret_cast<const uint8_t*>(msg.data()) + msg.size());
        if (buf.size() > kMaxMessageBytes) {
            cout << "[NetherNet] conn " << peer->connId << ": message too large, dropping\n";
            buf.clear();
            return;
        }
        if (remaining != 0) return;  // more segments to come
        complete.swap(buf);
    }
    if (complete.empty()) return;
    NetEvent ev;
    ev.type = NetEvent::Message;
    ev.connId = peer->connId;
    ev.data = std::move(complete);
    pushEvent(std::move(ev));
}

static void attachChannel(const shared_ptr<Peer>& peer, const shared_ptr<rtc::DataChannel>& dc) {
    const bool isReliable = (dc->label() == kReliableLabel);
    weak_ptr<Peer> weak = peer;
    {
        lock_guard<mutex> lock(peer->bufMutex);
        (isReliable ? peer->reliable : peer->unreliable) = dc;
    }
    dc->onMessage([weak, isReliable](rtc::message_variant m) {
        if (auto* bin = get_if<rtc::binary>(&m)) onSegment(weak, isReliable, *bin);
    });
    dc->onClosed([weak, isReliable]() {
        // Losing the reliable channel ends the session.
        if (isReliable) if (auto p = weak.lock()) reportClosed(p->connId);
    });
    if (isReliable) {
        auto markOpen = [weak]() {
            auto p = weak.lock();
            if (!p || p->opened.exchange(true)) return;
            NetEvent ev;
            ev.type = NetEvent::Open;
            ev.connId = p->connId;
            pushEvent(std::move(ev));
        };
        dc->onOpen(markOpen);
        if (dc->isOpen()) markOpen();  // already open by the time we attached
    }
}

// ---- answer post-processing: advertise our public IP ----
// A server behind NAT only gathers private addresses. Duplicate the first UDP
// host candidate with the configured public IP (as a server-reflexive
// candidate on the same port) so remote players have something reachable.
static string injectPublicCandidate(const string& sdp, const string& publicIp) {
    if (publicIp.empty()) return sdp;
    const string eol = (sdp.find("\r\n") != string::npos) ? "\r\n" : "\n";
    size_t pos = 0;
    string hostIp, hostPort, prio;
    size_t lastCandEnd = string::npos;
    while (pos < sdp.size()) {
        size_t nl = sdp.find('\n', pos);
        size_t lineEnd = (nl == string::npos) ? sdp.size() : nl + 1;
        string line = sdp.substr(pos, lineEnd - pos);
        if (line.rfind("a=candidate:", 0) == 0) {
            lastCandEnd = lineEnd;
            if (hostIp.empty()) {
                istringstream ss(line);
                vector<string> t;
                string tok;
                while (ss >> tok) t.push_back(tok);
                // a=candidate:F COMP PROTO PRIO IP PORT typ TYPE
                if (t.size() >= 8 && (t[2] == "UDP" || t[2] == "udp") && t[7] == "host" &&
                    t[4].find(':') == string::npos && t[4] != "127.0.0.1") {
                    hostIp = t[4];
                    hostPort = t[5];
                    prio = t[3];
                }
            }
        }
        pos = lineEnd;
    }
    if (hostIp.empty() || lastCandEnd == string::npos) return sdp;
    string extra = "a=candidate:99 1 UDP 1694498815 " + publicIp + " " + hostPort +
                   " typ srflx raddr " + hostIp + " rport " + hostPort + eol;
    string out = sdp;
    out.insert(lastCandEnd, extra);
    return out;
}

// ---- joining ----
bool handleJoinOffer(const string& networkId, uint32_t peerIp, string offerSdp,
                     string& answerSdp, string& error) {
    if (!g_running) { error = "server not running"; return false; }

    ClientAssertionInfo who = extractAndStripClientIdentity(offerSdp);

    auto peer = make_shared<Peer>();
    {
        lock_guard<mutex> lock(g_peersMutex);
        peer->connId = allocConnId();
        if (peer->connId == 0) { error = "too many connections"; return false; }
        peer->ip = peerIp;
        g_peers[peer->connId] = peer;
    }
    const uint32_t connId = peer->connId;

    cout << "[NetherNet] join offer from network id " << networkId << " (conn " << connId << ")"
         << (who.present ? "" : " [no identity assertion]");
    if (!who.displayName.empty()) cout << " name=" << who.displayName;
    cout << "\n";

    struct GatherSync { mutex m; condition_variable cv; bool done = false; };
    auto gather = make_shared<GatherSync>();

    try {
        const ServerConfig& cfg = getConfig();
        rtc::Configuration rc;
        rc.enableIceTcp = false;
        rc.portRangeBegin = cfg.webrtcPort;
        rc.portRangeEnd = cfg.webrtcPortEnd < cfg.webrtcPort ? cfg.webrtcPort : cfg.webrtcPortEnd;
        rc.enableIceUdpMux = (rc.portRangeBegin == rc.portRangeEnd);
        rc.maxMessageSize = 262144;  // matches what clients advertise

        peer->pc = make_shared<rtc::PeerConnection>(rc);

        weak_ptr<Peer> weak = peer;
        peer->pc->onStateChange([weak](rtc::PeerConnection::State s) {
            static const char* names[] = {"New", "Connecting", "Connected",
                                          "Disconnected", "Failed", "Closed"};
            auto p = weak.lock();
            if (!p) return;
            cout << "[NetherNet] conn " << p->connId << " peer state -> "
                 << names[static_cast<int>(s)] << "\n";
            // "Disconnected" can be a short ICE hiccup that recovers on its
            // own (common on phones). Only Failed/Closed are final; a peer that
            // is really gone goes Disconnected -> Failed after a timeout.
            if (s == rtc::PeerConnection::State::Failed ||
                s == rtc::PeerConnection::State::Closed) {
                reportClosed(p->connId);
            }
        });
        peer->pc->onGatheringStateChange([gather](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                lock_guard<mutex> lock(gather->m);
                gather->done = true;
                gather->cv.notify_all();
            }
        });
        peer->pc->onDataChannel([weak](shared_ptr<rtc::DataChannel> dc) {
            if (auto p = weak.lock()) attachChannel(p, dc);
        });

        // Giving the remote OFFER triggers libdatachannel's automatic ANSWER
        // and starts ICE gathering. We wait for gathering to finish because the
        // protocol uses a single request/response (no trickle ICE).
        peer->pc->setRemoteDescription(rtc::Description(offerSdp, rtc::Description::Type::Offer));

        {
            unique_lock<mutex> lock(gather->m);
            if (!gather->cv.wait_for(lock, chrono::seconds(10), [&] { return gather->done; })) {
                error = "ICE gathering timed out";
                throw runtime_error(error);
            }
        }

        auto local = peer->pc->localDescription();
        if (!local) { error = "no local description"; throw runtime_error(error); }
        string sdp = string(*local);
        sdp = injectPublicCandidate(sdp, getConfig().publicIp);
        answerSdp = addServerIdentity(sdp);
        if (answerSdp.empty()) { error = "could not sign answer"; throw runtime_error(error); }
        return true;
    } catch (const exception& e) {
        if (error.empty()) error = e.what();
        cout << "[NetherNet] join failed (conn " << connId << "): " << error << "\n";
        {
            lock_guard<mutex> lock(g_peersMutex);
            g_peers.erase(connId);
        }
        return false;
    }
}

// ---- sending ----
bool nethernetSend(uint32_t connId, const vector<uint8_t>& message) {
    auto peer = findPeer(connId);
    if (!peer) return false;
    shared_ptr<rtc::DataChannel> dc;
    {
        lock_guard<mutex> lock(peer->bufMutex);
        dc = peer->reliable;
    }
    if (!dc || !dc->isOpen()) return false;

    size_t segCount = message.empty() ? 1 : (message.size() + kMaxSegmentPayload - 1) / kMaxSegmentPayload;
    if (segCount > kMaxSegments) {
        cout << "[NetherNet] conn " << connId << ": message of " << message.size()
             << " bytes needs " << segCount << " segments (max " << kMaxSegments << ") - dropped\n";
        return false;
    }
    try {
        size_t off = 0;
        for (size_t i = 0; i < segCount; i++) {
            size_t n = min(kMaxSegmentPayload, message.size() - off);
            vector<std::byte> seg(1 + n);
            seg[0] = static_cast<std::byte>(segCount - 1 - i);
            if (n) memcpy(seg.data() + 1, message.data() + off, n);
            dc->send(seg.data(), seg.size());
            off += n;
        }
    } catch (const exception& e) {
        cout << "[NetherNet] send failed (conn " << connId << "): " << e.what() << "\n";
        return false;
    }
    return true;
}

void nethernetClose(uint32_t connId) {
    shared_ptr<Peer> peer;
    {
        lock_guard<mutex> lock(g_peersMutex);
        auto it = g_peers.find(connId);
        if (it == g_peers.end()) return;
        peer = it->second;
        g_peers.erase(it);
    }
    try { if (peer->pc) peer->pc->close(); } catch (...) {}
    // `peer` is released here, on the caller's (main) thread -- never inside a
    // libdatachannel callback, which would deadlock on its own thread join.
}

void reapStalePeers() {
    vector<uint32_t> stale;
    {
        lock_guard<mutex> lock(g_peersMutex);
        auto now = chrono::steady_clock::now();
        for (auto& [id, p] : g_peers)
            if (!p->opened && now - p->created > kHandshakeTimeout) stale.push_back(id);
    }
    for (uint32_t id : stale) {
        cout << "[NetherNet] conn " << id << " never finished connecting - dropped\n";
        nethernetClose(id);
    }
}

// ---- lifecycle ----
bool startNetherNet() {
    // Set LB_RTC_LOG=info (or debug) to see libdatachannel's ICE/DTLS/SCTP detail.
    rtc::LogLevel rtcLevel = rtc::LogLevel::Warning;
    if (const char* e = getenv("LB_RTC_LOG")) {
        string v = e;
        if (v == "debug") rtcLevel = rtc::LogLevel::Debug;
        else if (v == "info") rtcLevel = rtc::LogLevel::Info;
    }
    rtc::InitLogger(rtcLevel);
    if (!loadOrCreateServerKey("nethernet_identity.pem")) return false;
    g_running = true;
    if (!startSignalingServer()) {
        g_running = false;
        return false;
    }
    const ServerConfig& c = getConfig();
    cout << "[NetherNet] Signaling: TCP " << c.bindAddress << ":" << c.port
         << " | WebRTC: UDP " << c.webrtcPort;
    if (c.webrtcPortEnd > c.webrtcPort) cout << "-" << c.webrtcPortEnd;
    cout << (c.publicIp.empty() ? " | public-ip NOT set (LAN only)" : " | public-ip " + c.publicIp) << "\n";
    cout << "[NetherNet] Server key fingerprint: " << serverKeyFingerprint() << "\n";
    return true;
}

void stopNetherNet() {
    g_running = false;
    stopSignalingServer();
    vector<uint32_t> ids;
    {
        lock_guard<mutex> lock(g_peersMutex);
        for (auto& [id, p] : g_peers) ids.push_back(id);
    }
    for (uint32_t id : ids) nethernetClose(id);
    rtc::Cleanup();
}

}  // namespace nethernet
