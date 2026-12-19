#pragma once
#include "NbtTree.h"
#include <cstdint>
#include <string>

using namespace std;

// Gravity blocks: sand, red sand, gravel, concrete powder (every colour), anvils and the dragon egg.
//
// When the block underneath one of them is not solid, the block is removed from the world and a "falling_block"
// entity (AddActor) takes its place. The server moves that entity down every tick (MoveActorAbsolute); when it
// reaches the first solid block the entity is removed (RemoveActor) and the block is placed there for real
// (recorded in WorldEdits + broadcast as UpdateBlock). Things a falling block passes through / lands in are the
// same "replaceable" blocks placement uses: air, water, lava, short grass, snow layers, ...
//
// Call gravityCheckAround() after ANY block was placed or removed at (x, y, z):
//   * placed a gravity block in mid-air  -> it starts falling
//   * removed the block under a tower    -> the whole tower above starts falling
bool isGravityBlock(const string& blockName);
void gravityCheckAround(int32_t x, int32_t y, int32_t z);

// Ask BEFORE placing a gravity block at (x, y, z). False when the blocks already in the air below are enough to fill the
// column up to y: one more would end up higher than where it was placed.
bool gravityHasRoom(int32_t x, int32_t y, int32_t z);

// Called from the main server loop. tickFallingBlocks() advances the simulation at 20 ticks per second (it is cheap
// to call every loop iteration); fallingBlocksActive() lets the loop poll the network faster while blocks fall.
void tickFallingBlocks();
bool fallingBlocksActive();

// Server shutdown: put every block that is still in the air onto the ground so nothing is lost.
void landAllFallingBlocksNow();

// Safety net. recordBlockEdit() calls this for EVERY edit (place, break, a block starting to fall, a block landing...).
// The cell is only queued; the next tickFallingBlocks() re-runs gravityCheckAround() for it. So a gravity block is
// caught even when the edit did not come through the two call sites above (or raced with them).
void gravityNoteEdit(int32_t x, int32_t y, int32_t z);

// Startup, after loadBlockEdits(): sand / gravel / ... that was SAVED floating in the air (built before gravity existed,
// or left behind by an earlier bug) is dropped straight onto the ground. No entities: nobody is online yet.
void settleLooseGravityBlocksNow();

// Blocks in the air, for saving across restarts (EntitySave.h).
Tag saveFallingBlocks();
void loadFallingBlocks(const Tag& list);
uint64_t fallingBlocksRevision();             // changes when a block starts or stops falling
