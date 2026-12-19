#pragma once
#include <string>
#include "../../LBNet/Server/Clients.h"
#include "NbtTree.h"

// Dropped items ("item entities"). They live on the server, so they stay when the player who dropped them
// leaves. They are picked up by walking over them and disappear after 5 minutes. (Saved across restarts, see EntitySave.h.)

// Drops `stack` at (x, y, z) with a starting velocity (blocks per tick). pickupDelayMs: vanilla uses
// 500 ms for block drops and 2000 ms for items a player throws.
void spawnDroppedItem(const ClientState::ItemStackSlot& stack, float x, float y, float z,
                      float vx, float vy, float vz, int pickupDelayMs);
void spawnBlockDrop(const ClientState::ItemStackSlot& stack, int32_t bx, int32_t by, int32_t bz);
void throwDroppedItem(const ClientState& from, const ClientState::ItemStackSlot& stack);

void tickItemEntities();      // called from the main loop, runs at 20 ticks per second
bool itemEntitiesMoving();    // true while something is in the air (the loop then polls faster)

Tag saveDroppedItems();                      // list of compounds
void loadDroppedItems(const Tag& list);      // adds to what is there
uint64_t droppedItemsRevision();             // changes when an item appears, goes or changes count
void forgetItemViewer(int64_t playerEntityId);  // the client dropped its entities (dimension change)
