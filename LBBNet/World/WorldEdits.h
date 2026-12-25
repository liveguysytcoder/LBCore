#pragma once
#include <functional>
#include <map>
#include <tuple>
#include <string>
#include <cstdint>
#include "Dimension.h"

using namespace std;

// ---------------------------------------------------------------------------
// Every block a player has broken or placed, keyed by absolute block
// coordinates. Each edit now stores BOTH the block name and its exact network
// block hash (runtime id) -- the hash is what carries the full block state
// (stairs direction, log axis, slab half, ...), the name alone cannot.
//
// Edits are persisted to worlds/<level>/block_edits.bin (append-only log, loaded
// by loadBlockEdits() at startup) so builds survive a restart.
// ---------------------------------------------------------------------------
struct BlockEdit { string name; int32_t hash; };
// One map per dimension; blockEdits() is the current one (Dimension.h).
extern map<tuple<int32_t, int32_t, int32_t>, BlockEdit> g_dimensionEdits[kDimensionCount];
inline map<tuple<int32_t, int32_t, int32_t>, BlockEdit>& blockEdits() { return g_dimensionEdits[currentDimension()]; }

// Hash of `name` with its default states (bedrock needs infiniburn_bit=0).
int32_t defaultBlockHash(const string& name);

// Record a block with an explicit hash (placing a state-carrying block).
void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName, int32_t hash);
// Record a block with default states (breaking -> "minecraft:air").
void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName);

// Edits made between begin and end share one open log file (nesting is fine). Purely a speed-up for bursts.
void beginEditBatch();
void endEditBatch();

bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName);
bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName, int32_t& outHash);
bool chunkHasEdits(int32_t chunkX, int32_t chunkZ);

// The block really at (x,y,z): an edit, else the default superflat terrain.
string trueBlockAt(int32_t x, int32_t y, int32_t z);
int32_t trueBlockHashAt(int32_t x, int32_t y, int32_t z);

// Persistence. Call once at startup after the world folder exists.
void loadBlockEdits(const string& worldPath);

// ---- block entities and block changes ----
// Called by recordBlockEdit for every edit that changes the block's NAME, before the change is applied, with the
// dimension current at that time. Furnaces and brewing stands use it to drop their contents when they are broken. Any number of
// hooks can be added; each is called, so each must ignore blocks that are not its own.
typedef std::function<void(int dimension, int32_t x, int32_t y, int32_t z, const std::string& oldName, const std::string& newName)> BlockChangeHook;
void addBlockChangeHook(BlockChangeHook hook);

// While one of these exists recordBlockEdit keeps the block's saved block entity and calls no hook: for
// changing a block into another state of itself (a furnace lighting up).
struct KeepBlockEntity {
    KeepBlockEntity();
    ~KeepBlockEntity();
    KeepBlockEntity(const KeepBlockEntity&) = delete;
    KeepBlockEntity& operator=(const KeepBlockEntity&) = delete;
};
