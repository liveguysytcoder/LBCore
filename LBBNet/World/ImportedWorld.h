#pragma once
// A vanilla map loaded read-only and served to players. LBCore's own changes (broken/placed
// blocks, player data) live elsewhere; the source map is never modified.
#include "NbtTree.h"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Throws std::runtime_error if the map cannot be read at all.
void loadImportedWorld(const std::string& path);
bool importedWorldActive();
// True if this is a world folder that already holds real Mojang chunk data.
bool isVanillaWorldFolder(const std::string& path);

// The map's block (air where the map has nothing).
void importedBlockAt(int32_t x, int32_t y, int32_t z, std::string& name, int32_t& hash);

// The map's second block layer at x,y,z (what the map stores inside a block, normally waterlogged water).
// False, and name/hash untouched, when the map has nothing there.
bool importedExtraLayerAt(int32_t x, int32_t y, int32_t z, std::string& name, int32_t& hash);

// The stored block without the neighbour fix-ups (fences, stairs, doors), so nothing around it is decoded. For maps.
void importedRawBlockAt(int32_t x, int32_t y, int32_t z, std::string& name, int32_t& hash);
// The decoded-section cache of one column: whether anything is in it, and dropping it (it is decoded again when needed).
bool importedColumnCached(int32_t chunkX, int32_t chunkZ);
void importedDropColumn(int32_t chunkX, int32_t chunkZ);

// Highest sub-chunk index with data in this column, or -5 if the column is empty.
int importedTopSubChunk(int32_t chunkX, int32_t chunkZ);

// Optional override of single blocks: return true and set `hash` to replace the block at x,y,z.
using BlockOverride = std::function<bool(int32_t, int32_t, int32_t, int32_t&)>;
// All block, biome and entity functions below act on currentDimension() (Dimension.h). The Nether also
// works without a map: chunks it lacks get generated terrain.
// Network sub-chunk (version 9).
// `over` replaces layer-0 blocks (and clears the cell's second layer); `over1` then replaces second-layer blocks
// (the water inside waterlogged blocks), see World/Liquids.h.
void appendImportedSubChunk(std::vector<uint8_t>& buf, int32_t chunkX, int32_t chunkZ, int yIndex,
                            const BlockOverride& over, const BlockOverride& over1 = BlockOverride());
// Biome column of an imported chunk in network form (24 section storages, as LevelChunk expects after the
// sub-chunks), read from whatever biome data the map holds (1.18+ 3D, 2D, or pre-1.0 terrain records).
// Chunks without readable biome data, and biome ids the client does not know, come out as plains (logged).
void appendImportedBiomes(std::vector<uint8_t>& buf, int32_t chunkX, int32_t chunkZ);
// The map's biome id at x,y,z, or -1 if the chunk is not loaded or y is outside -64..319. For tests and tools.
int importedBiomeAt(int32_t x, int32_t y, int32_t z);
// Signs, chests, ... as network NBT. `skip` drops entities whose block has since been changed.
void appendImportedBlockEntities(std::vector<uint8_t>& buf, int32_t chunkX, int32_t chunkZ,
                                 const std::function<bool(int32_t, int32_t, int32_t)>& skip,
                                 int onlySubChunk = 1000); // 1000: the whole column

// The saved block entity (as stored, chest items included) at x,y,z.
bool importedBlockEntity(int32_t x, int32_t y, int32_t z, Tag& out);

// Feet position for new players.
void importedSpawn(int32_t& x, int32_t& y, int32_t& z);

// The spawn level.dat itself asks for, before any safety check. False if level.dat is missing or
// unreadable or has no usable SpawnX/SpawnZ. `hasY` is false when SpawnY is absent (the caller then
// picks the surface); a SpawnY that is present but out of range is still reported as is.
bool importedLevelSpawn(int32_t& x, int32_t& y, int32_t& z, bool& hasY);
// A whole-number value from the map's level.dat ("dodaylightcycle", "Time", "currentTick" ...). False when no map is loaded,
// level.dat does not have the key, or it is not stored as a number.
bool importedLevelInt(const std::string& key, int64_t& out);

// The loaded chunks (chunk coordinates) nearest to block column x,z, nearest first, at most `limit`.
void importedNearestChunks(int32_t x, int32_t z, size_t limit, std::vector<std::pair<int32_t, int32_t>>& out);

// Raw entity records of the map, kept for the entity loader (MapEntities.h). Moved out, so call it once.
struct ImportedEntityRecords {
    std::map<std::string, std::string> actors;                                      // digp... / actorprefix... keys
    std::vector<std::pair<std::pair<int32_t, int32_t>, std::string>> legacy;        // chunk tag 0x32 (before 1.18.30)
    std::vector<std::pair<std::pair<int32_t, int32_t>, std::string>> netherLegacy;  // the same, in the Nether
    std::vector<std::pair<std::pair<int32_t, int32_t>, std::string>> endLegacy;     // and in the End
};
ImportedEntityRecords takeImportedEntityRecords();
