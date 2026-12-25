#pragma once
// Everything LBCore changes about a world lives in its state folder (worlds/<name>...):
//   base_map[.mcworld]    working copy of the imported map; the original is only ever read
//   block_edits.bin       broken / placed blocks (WorldEdits.h)
//   block_data.nbt        block entities of placed blocks
//   entities.nbt          dropped items and falling blocks (EntitySave.h)
// Dimension 0 (Overworld) uses the folder itself, others use dimension_<n>/ inside it.
#include "NbtTree.h"
#include <cstdint>
#include <string>

std::string dimensionDir(const std::string& stateDir, int dimension);

// One compound per file, written atomically. readNbtFile returns false if there is no usable file;
// an unreadable one is renamed to <name>.damaged so that it is not overwritten.
bool writeNbtFile(const std::string& path, const Tag& root);
bool readNbtFile(const std::string& path, Tag& out);

// The map path to load: the working copy, made from `source` on first use. Falls back to `source`
// (still read-only) if a copy cannot be made.
std::string prepareWorkingMap(const std::string& source, const std::string& stateDir);

// Reset is carried out at the next start, before anything is loaded.
bool scheduleWorldReset();                      // false if it could not be recorded
// `source` is the original map, "" for LBCore's own world. The old state is moved to
// backup_before_reset/. True if a pending reset was carried out.
bool applyPendingReset(const std::string& stateDir, const std::string& source);

// ---- block entities of placed blocks ----
void loadBlockData(const std::string& stateDir);       // also remembers stateDir for saving
void setBlockData(int dimension, const Tag& entity);   // needs int tags x, y, z
void removeBlockData(int dimension, int32_t x, int32_t y, int32_t z);
// Many entities change often (furnaces): set them without writing the file each time, then flush once.
void setBlockDataDeferred(int dimension, const Tag& entity);
void flushBlockData();
const Tag* blockDataAt(int dimension, int32_t x, int32_t y, int32_t z);
// Appends the network NBT of every saved block entity in a chunk. onlySubChunk 1000: all heights.
void appendBlockData(std::vector<uint8_t>& out, int dimension, int32_t chunkX, int32_t chunkZ, int onlySubChunk = 1000);

// A new block entity for a block a player placed, or false if that block has none.
bool placedBlockData(const std::string& blockName, int32_t x, int32_t y, int32_t z, float yaw, Tag& out);
