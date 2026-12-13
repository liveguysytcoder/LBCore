#include "HttpSignaling.h"
#include "NetherNetServer.h"
#include "Clients.h"
#include "Config.h"
#include "../Platform.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#ifndef _WIN32
#include <sys/time.h>
#endif

using namespace std;

namespace nethernet {

static socket_t g_listenFd = kInvalidSocket;
static atomic<bool> g_running{false};
static thread g_acceptThread;

static const size_t kMaxHeaderBytes = 16 * 1024;
static const size_t kMaxBodyBytes = 1024 * 1024;  // SDP + identity token is a few KB

static string lower(string s) {
    transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return tolower(c); });
    return s;
}

static void sendAll(socket_t fd, const string& data) {
    size_t off = 0;
    while (off < data.size()) {
        int n = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

static void respond(socket_t fd, int code, const char* reason, const string& contentType,
                    const string& body) {
    string head = "HTTP/1.1 " + to_string(code) + " " + reason + "\r\n" +
                  "Content-Type: " + contentType + "\r\n" +
                  "Content-Length: " + to_string(body.size()) + "\r\n" +
                  "Connection: close\r\n\r\n";
    sendAll(fd, head + body);
}

static string jsonEsc(const string& s) {
    string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}

static string serverInfoJson() {
    const ServerConfig& c = getConfig();
    string gm = lower(c.gamemode);
    int gameType = (gm == "creative") ? 1 : (gm == "adventure") ? 2 : 0;
    return "{\"name\":\"" + jsonEsc(c.motd) + "\"," +
           "\"level\":\"" + jsonEsc(c.levelName) + "\"," +
           "\"protocol\":" + to_string(c.protocolVersion) + "," +
           "\"version\":\"" + jsonEsc(c.gameVersion) + "\"," +
           "\"players\":" + to_string(g_clientCount.load()) + "," +
           "\"maxPlayers\":" + to_string(c.maxPlayers) + "," +
           "\"gameType\":" + to_string(gameType) + "}";
}

// Reads the request; returns false on malformed/oversized/timeout.
static bool readRequest(socket_t fd, string& method, string& path, map<string, string>& headers,
                        string& body) {
    string buf;
    size_t headerEnd = string::npos;
    char tmp[4096];
    while (headerEnd == string::npos) {
        int n = recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) return false;
        buf.append(tmp, (size_t)n);
        headerEnd = buf.find("\r\n\r\n");
        if (buf.size() > kMaxHeaderBytes && headerEnd == string::npos) return false;
    }
    string head = buf.substr(0, headerEnd);
    body = buf.substr(headerEnd + 4);

    size_t lineEnd = head.find("\r\n");
    string reqLine = head.substr(0, lineEnd);
    size_t sp1 = reqLine.find(' ');
    size_t sp2 = (sp1 == string::npos) ? string::npos : reqLine.find(' ', sp1 + 1);
    if (sp2 == string::npos) return false;
    method = reqLine.substr(0, sp1);
    path = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t q = path.find('?');
    if (q != string::npos) path.resize(q);

    size_t pos = (lineEnd == string::npos) ? head.size() : lineEnd + 2;
    while (pos < head.size()) {
        size_t e = head.find("\r\n", pos);
        string line = head.substr(pos, e == string::npos ? string::npos : e - pos);
        size_t colon = line.find(':');
        if (colon != string::npos) {
            string v = line.substr(colon + 1);
            size_t s = v.find_first_not_of(" \t");
            headers[lower(line.substr(0, colon))] = (s == string::npos) ? "" : v.substr(s);
        }
        if (e == string::npos) break;
        pos = e + 2;
    }

    size_t contentLength = 0;
    auto it = headers.find("content-length");
    if (it != headers.end()) {
        try { contentLength = (size_t)stoull(it->second); } catch (...) { return false; }
    }
    if (contentLength > kMaxBodyBytes) return false;

    auto ex = headers.find("expect");
    if (ex != headers.end() && lower(ex->second) == "100-continue" && body.size() < contentLength)
        sendAll(fd, "HTTP/1.1 100 Continue\r\n\r\n");

    while (body.size() < contentLength) {
        int n = recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) return false;
        body.append(tmp, (size_t)n);
    }
    body.resize(contentLength);
    return true;
}

static void handleConnection(socket_t fd, uint32_t peerIp) {
#ifdef _WIN32
    DWORD timeout = 10 * 1000;  // Winsock takes milliseconds
#else
    timeval timeout{10, 0};
#endif
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));

    string method, path, body;
    map<string, string> headers;
    if (!readRequest(fd, method, path, headers, body)) {
        respond(fd, 400, "Bad Request", "text/plain", "bad request");
        closeSocket(fd);
        return;
    }

    if (method == "GET" && (path == "/v1/join" || path == "/v1/join/")) {
        respond(fd, 200, "OK", "application/json", serverInfoJson());
    } else if (method == "POST" && path.rfind("/v1/join/", 0) == 0 && path.size() > 9) {
        string networkId = path.substr(9);
        string answer, err;
        if (handleJoinOffer(networkId, peerIp, body, answer, err))
            respond(fd, 200, "OK", "application/sdp", answer);
        else
            respond(fd, 500, "Internal Server Error", "text/plain", err);
    } else {
        respond(fd, 404, "Not Found", "text/plain", "not found");
    }
    closeSocket(fd);
}

bool startSignalingServer() {
    const ServerConfig& cfg = getConfig();
    g_listenFd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listenFd == kInvalidSocket) { cout << "[NetherNet] ERROR: cannot create TCP socket\n"; return false; }
#ifndef _WIN32
    // Not on Windows: there SO_REUSEADDR lets a second process bind a port that is already in use.
    int yes = 1;
    setsockopt(g_listenFd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg.port);
    if (inet_pton(AF_INET, cfg.bindAddress.c_str(), &addr.sin_addr) != 1) addr.sin_addr.s_addr = INADDR_ANY;

    if (::bind(g_listenFd, (sockaddr*)&addr, sizeof(addr)) < 0 || listen(g_listenFd, 64) < 0) {
        cout << "[NetherNet] ERROR: cannot listen on TCP " << cfg.bindAddress << ":" << cfg.port
             << " (port already in use?)\n";
        closeSocket(g_listenFd);
        g_listenFd = kInvalidSocket;
        return false;
    }

    g_running = true;
    g_acceptThread = thread([] {
        while (g_running) {
            sockaddr_in peer;
            socklen_t len = sizeof(peer);
            socket_t fd = accept(g_listenFd, (sockaddr*)&peer, &len);
            if (fd == kInvalidSocket) { if (!g_running) break; continue; }
            // One short-lived thread per signaling request; the heavy work
            // (ICE gathering) blocks for up to a few seconds.
            thread(handleConnection, fd, (uint32_t)peer.sin_addr.s_addr).detach();
        }
    });
    return true;
}

void stopSignalingServer() {
    g_running = false;
    if (g_listenFd != kInvalidSocket) {
        shutdownSocket(g_listenFd);
        closeSocket(g_listenFd);
        g_listenFd = kInvalidSocket;
    }
    if (g_acceptThread.joinable()) g_acceptThread.join();
}

}  // namespace nethernet
