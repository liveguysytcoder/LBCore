#pragma once
// Turns a block as saved by any game version into the current name + states the client knows.
#include "NbtTree.h"
#include <cstdint>
#include <map>
#include <string>

struct BlockDesc {
    std::string name;                    // "minecraft:..."
    std::map<std::string, Tag> states;
    bool needsConnections = false;       // fence/pane/wall/wire saved before connection states existed
    bool needsCorner = false;            // stair saved before the corner state existed
    bool needsDoorHalf = false;          // data-value doors split their states between the two halves
    bool known = true;
    std::string note;                    // non-empty: something was unsupported and should be logged
};

// A palette entry read from disk ({name, states, version} or {name, val}).
BlockDesc upgradePaletteEntry(const Tag& entry);
// Numeric id + data value (pre-1.2.13 chunks).
BlockDesc upgradeLegacyBlock(int id, int meta);
int32_t blockDescHash(const BlockDesc& b);
// The reverse: the states of block `name` whose hash is `hash`, found by trying every combination the client knows.
// False for an unknown block or a hash that no combination gives.
bool decodeBlockHash(const std::string& name, int32_t hash, BlockDesc& out);
