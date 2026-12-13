#pragma once
#include <vector>
#include <cstdint>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Queues one game packet and immediately flushes it as its own batch. Handy
// for the occasional lone packet; prefer queueGamePacket() + one
// flushGamePackets() for any group of related packets.
//
// (`sock` is a vestigial argument -- NetherNet has no server socket; see
// LBNet/Server/Server.h. `clientAddr` is the synthesized connection handle.)
void sendGamePacket(int sock, sockaddr_in clientAddr, ClientState& state,
                     const vector<uint8_t>& packetBody);

// Queues a packet body onto state.pendingBatch without sending anything.
// Confirmed against gophertunnel's real Conn.WritePacket(), which only ever
// buffers -- call flushGamePackets() to actually combine everything queued
// since the last flush into one compressed batch and send it. Prefer this
// pairing over sendGamePacket() for any group of packets that logically
// belong together (StartGame+ItemRegistry, a ResourcePackClientResponse
// reply, the RequestChunkRadius-triggered spawn burst, ...) -- see the
// comment in flushGamePackets() (GamePacketSender.cpp) for why that
// grouping is what real servers actually do on the wire.
void queueGamePacket(ClientState& state, const vector<uint8_t>& packetBody);

// Sends everything queued via queueGamePacket() since the last flush, as
// ONE combined encrypted batch. No-op if nothing is queued.
void flushGamePackets(int sock, sockaddr_in clientAddr, ClientState& state);
