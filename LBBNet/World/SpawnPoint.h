#pragma once
// Where players join and respawn.
//
// The spawn point comes from the world's level.dat (SpawnX/SpawnY/SpawnZ -- the map's own level.dat for an
// imported vanilla map, <world>/level.dat for LBCore's own world). It is used as is when a player can safely
// stand there. If level.dat has no spawn, has no SpawnY (or the vanilla "not set yet" value 32767), or the
// spot is unsafe (inside blocks, over a drop, in water/lava, on a harmful block, no chunk there, ...), the
// nearest safe spot is used instead. Nothing here hardcodes a map, a coordinate or a block layout: it only
// asks the world "what block is at x,y,z", so any vanilla map -- old or new -- works the same way.
//
// "Safe" means: feet and head blocks are free of collision and harmless (air, plants, carpets, ...), and the
// block below is a solid, harmless block to stand on (not air, water, lava, fire, cactus, magma, a web, ...).
// The position is a FEET block; the player stands at its centre (x + 0.5, y, z + 0.5), eyes 1.62 higher.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Name of the block at x,y,z, e.g. "minecraft:air". Must not throw; air where the world has nothing.
using SpawnBlockFn = std::function<std::string(int32_t x, int32_t y, int32_t z)>;

struct SpawnSpot { int32_t x = 0, y = 0, z = 0; };

// How the world looks to the spawn search. Only blockAt is required; the others make the search faster
// and let it reach loaded chunks far away from the wanted spot.
struct SpawnWorldView {
    SpawnBlockFn blockAt;
    int32_t minY = -64;                 // lowest block of the Overworld
    int32_t maxY = 319;                 // highest block
    // Highest y that may hold a non-air block in chunk (cx, cz), or INT32_MIN when the chunk has nothing.
    // Without it, every column is scanned over the full height.
    std::function<int32_t(int32_t cx, int32_t cz)> topOfChunk;
    // The loaded chunks nearest to block column x,z, nearest first (at most `limit`), as chunk coordinates.
    // Used when nothing safe exists close to the wanted spot (e.g. spawn over void or outside the map).
    std::function<void(int32_t x, int32_t z, size_t limit, std::vector<std::pair<int32_t, int32_t>>& out)> nearestChunks;
};

enum class SpawnResult {
    Exact,        // the wanted spot is safe (or, with no SpawnY, the surface of the wanted column)
    Moved,        // the wanted spot was unsafe or unusable; `out` is the nearest safe spot
    NoSafeSpot,   // nothing safe anywhere reachable; `out` is a last resort the caller should log
};

// True if a player can safely stand with their feet in block x,y,z.
bool isSafeSpawnSpot(const SpawnWorldView& w, int32_t x, int32_t y, int32_t z);

// Finds where to put a player who should spawn at (tx, ty, tz). With hasY false (or ty outside the build
// height, e.g. the vanilla "unset" 32767) only the column matters and the highest safe spot in it is taken.
// Never throws; unusable input (huge coordinates, a world that cannot be read) ends in NoSafeSpot.
SpawnResult findSafeSpawn(const SpawnWorldView& w, int32_t tx, int32_t ty, int32_t tz, bool hasY, SpawnSpot& out);

// ---- used by the server ----------------------------------------------------------------------------------

// Call once at startup, after the world and its saved block edits are loaded. Reads the spawn from level.dat
// (the imported map's, or <worldPath>/level.dat) and resolves it. `blockAt` is normally trueBlockAt (map plus
// players' edits); `chunkEdited` (optional) says whether players edited chunk cx,cz, so a column the map has
// no data for but players built in is still considered.
void initWorldSpawn(const std::string& worldPath, const SpawnBlockFn& blockAt,
                    const std::function<bool(int32_t cx, int32_t cz)>& chunkEdited = nullptr);

// The feet block where new and respawning players are placed. Cheap: the cached answer is re-checked against
// the world each call and only searched again if players built over or dug out the old spot.
void worldSpawn(int32_t& x, int32_t& y, int32_t& z);

// Same spot as exact feet coordinates: the centre of the block, feet on its floor.
void worldSpawnFeet(float& x, float& feetY, float& z);
