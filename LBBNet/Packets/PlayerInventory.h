#pragma once
#include <string>
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// An item as it should appear in a player's inventory: identity + the block state it places.
struct ResolvedItem {
    string name;             // "minecraft:oak_planks"
    uint32_t aux = 0;
    int32_t blockRuntimeId = 0;   // block-state hash for placeable blocks, 0 for plain items
    string nbt;              // raw little-endian user-data NBT (empty = none)
};

// Accepts "apple" or "minecraft:apple" (any case). False if the game has no such item.
// `data` is only applied to plain items (potions, arrows ...): a block's variant is
// part of its name/hash, so it is ignored there.
bool resolveItemName(const string& userInput, int data, ResolvedItem& out);

// Human-readable name for messages: "minecraft:oak_planks" -> "Oak Planks".
string prettyItemName(const string& itemName);

// Adds up to `count` of the item: tops up matching stacks first (hotbar, then
// inventory), then fills empty slots (hotbar first). Returns how many were added.
// Does NOT send anything -- call resyncInventory() afterwards.
int addItemToInventory(ClientState& s, const ResolvedItem& item, int count);

// Sends the full inventory to the player, flushes, and tells other players if the
// item in the selected hotbar slot changed.
void resyncInventory(ClientState& s);
