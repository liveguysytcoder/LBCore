#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "../Platform.h"

// NetherNet transport: the WebRTC half. (HttpSignaling.* is the HTTP half.)
//
// Threading model -- IMPORTANT:
//   * libdatachannel calls back on its own threads, and the HTTP signaling
//     server runs on its own threads. NONE of them touch game state.
//   * They only push NetEvents into a queue. The server's main loop
//     (LBNet/Server/Server.cpp) pops them and runs ALL game logic on that one
//     thread, exactly like the old single-threaded UDP loop did. That keeps
//     the existing (non-thread-safe) game code safe without any locking.
//   * Sending (nethernetSend) is called from the main thread and is safe.
namespace nethernet {

struct NetEvent {
    enum Type { Open, Message, Close } type = Close;
    uint32_t connId = 0;
    std::vector<uint8_t> data;  // Message: one complete, reassembled game message
};

// Starts the signaling HTTP server and prepares WebRTC. Returns false (and
// logs why) if the identity key or the TCP listener could not be set up.
bool startNetherNet();
void stopNetherNet();

// Blocks up to timeoutMs for the next event. Returns false on timeout.
bool popNetEvent(NetEvent& ev, int timeoutMs);

// Sends one game message (a compression-wrapped batch) to a connection,
// splitting it into NetherNet segments. Returns false if the connection is gone.
bool nethernetSend(uint32_t connId, const std::vector<uint8_t>& message);

// Closes a connection from our side (e.g. after sending Disconnect).
void nethernetClose(uint32_t connId);

// Drops half-open connections that never completed the data channel handshake.
// Call periodically from the main loop.
void reapStalePeers();

// Called by the HTTP layer for POST /v1/join/{networkId}.
// On success fills `answerSdp` with the complete (identity-signed) answer.
bool handleJoinOffer(const std::string& networkId, uint32_t peerIpNetworkOrder,
                     std::string offerSdp, std::string& answerSdp, std::string& error);

// The game layer identifies a client by a sockaddr_in. For NetherNet it is
// synthesized: real IP from signaling + the connection id in the port field.
sockaddr_in connIdToAddr(uint32_t connId, uint32_t ipNetworkOrder);
uint32_t addrToConnId(const sockaddr_in& addr);
uint32_t connIdToIp(uint32_t connId);  // network order, 0 if unknown

}  // namespace nethernet
