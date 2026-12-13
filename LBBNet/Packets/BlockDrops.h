#pragma once
#include <string>
#include <vector>
#include <cstdint>

using namespace std;

struct BlockDrop {
    string item;   // "minecraft:cobblestone"
    int count;
};

// What breaking a block gives a SURVIVAL player. `blockName` is the block
// ("minecraft:stone"), `blockHash` its exact block-state hash (finds the right item
// for variants such as stair/slab direction or wood type).
//
// Simplifications vs. vanilla (documented, deliberate): the tool in hand is NOT
// checked (stone gives cobblestone even by hand), there is no silk touch / fortune,
// and chance drops (leaves -> saplings, gravel -> flint) are not rolled. Drops are
// spawned as item entities (World/ItemEntities.h).
void blockDrops(const string& blockName, int32_t blockHash, vector<BlockDrop>& out);
