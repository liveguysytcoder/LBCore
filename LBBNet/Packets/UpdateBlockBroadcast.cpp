#include "UpdateBlockBroadcast.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"

using namespace std;

namespace {
void appendUpdateBlock(vector<uint8_t>& packet, int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    // CONFIRMED against gophertunnel's real packet/update_block.go:
    // Position (BlockPos, 3 zigzag varint32) -> NewBlockRuntimeID
    // (varuint32) -> Flags (varuint32) -> Layer (varuint32).
    // NewBlockRuntimeID is a HASH here, not a sequential id, matching this
    // project's BlockNetworkIdsAreHashes=true (see StartGamePacket.cpp).
    writeVarInt(packet, 21); // UpdateBlock
    writeZigZag32(packet, x);
    writeZigZag32(packet, y);
    writeZigZag32(packet, z);
    writeVarInt(packet, static_cast<uint32_t>(blockHash));
    writeVarInt(packet, 2); // Flags = BlockUpdateNetwork (1 << 1)
    writeVarInt(packet, 0); // Layer = 0 (main layer)
}
} // namespace

void broadcastUpdateBlock(int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    vector<uint8_t> packet;
    appendUpdateBlock(packet, x, y, z, blockHash);

    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void sendUpdateBlockTo(ClientState& client, int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    vector<uint8_t> packet;
    appendUpdateBlock(packet, x, y, z, blockHash);
    queueGamePacket(client, packet);
    flushGamePackets(serverSocket, client.addr, client);
}

// broadcastLevelEventDestroyBlock() removed -- see this file's header for
// why (it was a real packet type, but not one Dragonfly actually sends for
// a block break).
