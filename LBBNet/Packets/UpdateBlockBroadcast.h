#pragma once
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

// Sends UpdateBlock (21 / 0x15) for (x, y, z) to every currently spawned
// client -- not just whichever one triggered the change. Shared by
// PlayerActionPacket.cpp (breaking) and InventoryTransactionPacket.cpp
// (placing), which is why this isn't a private static function in either
// file the way the single-client version used to be: both need the exact
// same "tell everyone" behaviour, and having it in one place means a future
// third source of block changes (a dispenser, a piston) gets it for free
// too.
void broadcastUpdateBlock(int32_t x, int32_t y, int32_t z, int32_t blockHash);

// ADDED for the reach/anti-cheat correction path: sends UpdateBlock for
// (x, y, z) to exactly ONE client (not a broadcast). Both Bedrock clients'
// break and place actions are predicted locally the instant the player
// acts, before the server has said anything -- so when a break or place is
// rejected (too far away; see PlayerActionPacket.cpp /
// InventoryTransactionPacket.cpp), the rejecting client has already
// (wrongly) shown the change. This is what snaps JUST that client back to
// the real block, without telling every other client anything happened at
// all (since, as far as the server's concerned, nothing did).
void sendUpdateBlockTo(ClientState& client, int32_t x, int32_t y, int32_t z, int32_t blockHash);

// Same, for one layer: 0 is the block itself, 1 is the liquid inside a waterlogged block.
void sendUpdateBlockLayerTo(ClientState& client, int32_t x, int32_t y, int32_t z, int32_t blockHash, uint32_t layer);

// Liquid flow changes many blocks per tick. These queue the UpdateBlock for every spawned client that holds the chunk
// (no send yet); flushQueuedUpdateBlocks() then sends one batch per client.
void queueUpdateBlockForViewers(int32_t x, int32_t y, int32_t z, int32_t blockHash, uint32_t layer = 0);
void flushQueuedUpdateBlocks();

// REMOVED: broadcastLevelEventDestroyBlock() used to live here (LevelEvent
// 2001, ParticlesDestroyBlock). Taken back out on request: confirmed
// against Dragonfly's real ViewBlockUpdate() (server/session/world.go) that
// it sends ONLY UpdateBlock for a block change, never a LevelEvent -- this
// was an extra packet type a real Dragonfly server does not send, added
// speculatively last round to chase a particle-effect report, and it was
// never actually confirmed to be the cause. breakBlockAt()
// (PlayerActionPacket.cpp) now sends only UpdateBlock, matching Dragonfly
// exactly.
