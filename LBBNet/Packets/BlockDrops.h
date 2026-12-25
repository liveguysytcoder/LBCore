#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

using namespace std;

struct BlockDrop {
    string item;   // "minecraft:cobblestone"
    int count;
};

// What breaking a block gives a SURVIVAL player. `blockName` is the block
// ("minecraft:stone"), `blockHash` its exact block-state hash (finds the right item
// for variants such as stair/slab direction or wood type).
//
// `tool` is the stack in the breaker's hand (an empty slot = bare hand): it decides whether the block gives
// anything (pickaxe tiers, shovel for snow, shears / sword for cobweb, ...) and applies Fortune.
// nullptr = no player broke it (washed away by a liquid): no tool rules.
//
// Not done: Silk Touch, saplings / apples from leaves, crop growth stages. Drops are spawned as item
// entities (World/ItemEntities.h).
void blockDrops(const string& blockName, int32_t blockHash, vector<BlockDrop>& out,
                const ClientState::ItemStackSlot* tool = nullptr);
