#pragma once
// Turns block entities (signs, chests, banners, heads) as saved by any game version into what
// the client expects. Works on copies in memory; the map is never written.
#include "NbtTree.h"
#include <cstdint>
#include <string>
#include <vector>

// Rewrites old layouts in place (sign text, head rotation, item frame contents) and drops chest contents, which the
// client only receives when the chest is opened.
void upgradeBlockEntityForClient(Tag& entity);

// Classic little-endian NBT of a compound, as used in save files and item data.
std::string classicNbt(const Tag& root);

// The head block for a saved "SkullType", or "" if the type is unknown.
std::string skullBlockName(int64_t skullType);

struct ChestItem {
    int slot = 0;
    std::string name;             // current item name, known to the client
    uint16_t count = 0;
    uint32_t aux = 0;
    int32_t blockRuntimeId = 0;   // 0 for non-block items
    std::string nbt;              // classic little-endian NBT, empty = none
};
// Items of any container entity in map format (Slot / Name / Count / Damage / Block, or an old numeric id).
// Slots outside 0..maxSlots-1 are ignored. Items that cannot be identified are logged and left out.
std::vector<ChestItem> itemsFrom(const Tag& entity, int maxSlots);
// Contents of a chest entity (slots 0-26). Items that cannot be identified are logged and left out.
std::vector<ChestItem> chestItemsFrom(const Tag& entity);

// One saved item compound (any version: "Name"+"Damage", numeric "id", "Block") as the client knows it.
// False for empty slots and for items that cannot be identified (those are logged once).
bool savedItemFromTag(const Tag& item, ChestItem& out);
