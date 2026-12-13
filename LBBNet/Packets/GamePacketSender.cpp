#include "GamePacketSender.h"
#include "../../LBNet/NetherNet/NetherNetServer.h"
#include "DataTypeHelper.h"
#include "Compression.h"
#include <iostream>
#include <iomanip>
#include <algorithm>
#include <thread>
#include <chrono>
#include <utility>

using namespace std;

void queueGamePacket(ClientState& state, const vector<uint8_t>& packetBody) {
    // [DEBUG] Raw plaintext game-packet bytes (packet ID + fields), before
    // batching/encryption.
    cout << "[DEBUG] Queued game packet body (" << packetBody.size() << " bytes): ";
    for (uint8_t b : packetBody) {
        cout << hex << setw(2) << setfill('0') << (int)b << " ";
    }
    cout << dec << "\n";

    // Every packet in a Bedrock game-packet batch is its own
    // varint(length) + body inside the shared batch buffer -- this is
    // unchanged from before. What changes is WHERE this goes: onto
    // state.pendingBatch, to be combined with whatever else gets queued
    // before the next flushGamePackets() call, instead of being
    // immediately wrapped, encrypted, and sent on its own.
    writeVarInt(state.pendingBatch, (uint32_t)packetBody.size());
    state.pendingBatch.insert(state.pendingBatch.end(), packetBody.begin(), packetBody.end());
}

// Largest amount of raw (uncompressed) packet data put into one NetherNet
// message. A message may span at most 256 segments of ~10 KB (the segment
// counter is one byte), i.e. ~2.5 MB on the wire; staying far below that even
// for badly-compressing data means a big spawn burst (many chunks at once)
// can never overflow it. A single packet bigger than this is still sent whole.
static const size_t kMaxRawBatchBytes = 1024 * 1024;

// Wraps one batch (varint-length-prefixed packets) the way the client expects
// it once NetworkSettings has been negotiated, then hands it to NetherNet.
static void sendBatch(sockaddr_in clientAddr, ClientState& state, vector<uint8_t> batch) {
    // Compression: only after NetworkSettings was sent (state.compressionEnabled).
    // From then on EVERY batch begins with a 1-byte algorithm id.
    if (state.compressionEnabled) {
        vector<uint8_t> compressed;
        vector<uint8_t> withAlgoId;
        if (zlibCompress(batch, compressed)) {
            withAlgoId.reserve(compressed.size() + 1);
            withAlgoId.push_back(0x00); // 0 = zlib, as negotiated in NetworkSettingsPacket.cpp
            withAlgoId.insert(withAlgoId.end(), compressed.begin(), compressed.end());
        } else {
            // The client expects the id byte on every batch now, so fall back
            // to 0xFF ("not compressed") rather than sending no prefix at all.
            cout << "[GamePacketSender] zlib compression failed, sending batch uncompressed (algoId=255)\n";
            withAlgoId.reserve(batch.size() + 1);
            withAlgoId.push_back(0xFF);
            withAlgoId.insert(withAlgoId.end(), batch.begin(), batch.end());
        }
        batch = std::move(withAlgoId);
    }

    // NetherNet specifics vs. the old RakNet path:
    //   * no 0xFE game-packet marker in front of the batch,
    //   * no Minecraft-level encryption (DTLS already encrypts the channel),
    //   * no manual fragmenting / pacing -- nethernetSend() segments the
    //     message and the data channel handles reliability and ordering.
    if (!nethernet::nethernetSend(nethernet::addrToConnId(clientAddr), batch)) {
        cout << "[GamePacketSender] send failed - connection "
             << nethernet::addrToConnId(clientAddr) << " is gone\n";
    }
}

void flushGamePackets(int sock, sockaddr_in clientAddr, ClientState& state) {
    // queueGamePacket() only buffers (matching gophertunnel's WritePacket());
    // this is the actual send: everything queued since the last flush goes out
    // as one compressed batch -- or a few, if it is very large (see
    // kMaxRawBatchBytes). `sock` is unused: NetherNet has no server socket.
    (void)sock;
    if (state.pendingBatch.empty()) {
        return;
    }

    vector<uint8_t> all = std::move(state.pendingBatch);
    state.pendingBatch.clear();

    // Walk the queued packets (each is varint(length)+body) and cut the stream
    // into chunks at packet boundaries so no chunk exceeds kMaxRawBatchBytes.
    size_t chunkStart = 0;
    size_t cursor = 0;
    while (cursor < all.size()) {
        size_t probe = cursor;
        uint32_t len = readVarInt(all, probe);
        size_t next = min(all.size(), probe + (size_t)len);
        if (cursor > chunkStart && next - chunkStart > kMaxRawBatchBytes) {
            sendBatch(clientAddr, state,
                      vector<uint8_t>(all.begin() + chunkStart, all.begin() + cursor));
            chunkStart = cursor;
        }
        cursor = next;
    }
    if (cursor > chunkStart) {
        sendBatch(clientAddr, state,
                  vector<uint8_t>(all.begin() + chunkStart, all.begin() + cursor));
    }
}

void sendGamePacket(int sock, sockaddr_in clientAddr, ClientState& state,
                     const vector<uint8_t>& packetBody) {
    // Kept for any call site that genuinely needs to send a single packet
    // immediately on its own (queue + flush back to back). Prefer
    // queueGamePacket() + an explicit flushGamePackets() at the end of a
    // related group of packets wherever possible -- see the comment in
    // flushGamePackets() for why that grouping is what actually matches
    // real server behavior.
    queueGamePacket(state, packetBody);
    flushGamePackets(sock, clientAddr, state);
}
