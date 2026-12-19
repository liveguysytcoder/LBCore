#include "UpdateBlockBroadcast.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"

using namespace std;

namespace {
void appendUpdateBlock(vector<uint8_t>& packet, int32_t x, int32_t y, int32_t z, int32_t blockHash, uint32_t layer = 0) {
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
    writeVarInt(packet, layer); // Layer: 0 = the block, 1 = the liquid inside it (waterlogging)
}
} // namespace

void broadcastUpdateBlock(int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    vector<uint8_t> packet;
    appendUpdateBlock(packet, x, y, z, blockHash);

    forEachViewer([&](ClientState& c) {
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

void sendUpdateBlockLayerTo(ClientState& client, int32_t x, int32_t y, int32_t z, int32_t blockHash, uint32_t layer) {
    vector<uint8_t> packet;
    appendUpdateBlock(packet, x, y, z, blockHash, layer);
    queueGamePacket(client, packet);
    flushGamePackets(serverSocket, client.addr, client);
}

void queueUpdateBlockForViewers(int32_t x, int32_t y, int32_t z, int32_t blockHash, uint32_t layer) {
    vector<uint8_t> packet;
    appendUpdateBlock(packet, x, y, z, blockHash, layer);
    const pair<int32_t, int32_t> chunk{x >> 4, z >> 4};
    forEachViewer([&](ClientState& c) {
        if (!c.spawned || !c.sentChunks.count(chunk)) return;   // a client that does not hold the chunk gets it fresh later
        queueGamePacket(c, packet);
    });
}

void flushQueuedUpdateBlocks() {
    forEachClient([&](ClientState& c) {
        if (c.spawned && !c.pendingBatch.empty()) flushGamePackets(serverSocket, c.addr, c);
    });
}

// broadcastLevelEventDestroyBlock() removed -- see this file's header for
// why (it was a real packet type, but not one Dragonfly actually sends for
// a block break).
