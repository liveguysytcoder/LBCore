#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// The creative menu: the REAL vanilla creative inventory (4 tabs, grouped),
// generated into CreativeItemData.cpp. This replaces the old behaviour of
// dumping every registry item into the menu, which is what produced the
// "item.lava.name" entries (hidden technical items such as lava/water/fire
// have no display name) and the blank icons (block items need their BLOCK
// RUNTIME ID in the item stack so the client can draw them).
// ---------------------------------------------------------------------------

struct CreativeItemDef {
    const char* name;        // e.g. "minecraft:oak_log"
    int32_t networkId;       // id from this server's ItemRegistry
    uint32_t aux;            // item metadata value (potions, arrows, ...)
    int32_t blockRuntimeId;  // block-state hash for block items, 0 otherwise
    uint32_t nbtOffset;      // user-data NBT (enchanted books, banners, ...) inside kCreativeNbtBlob
    uint32_t nbtLen;         // 0 = none
};

struct CreativeGroupDef {
    uint8_t category;        // 1 Construction, 2 Nature, 3 Equipment, 4 Items
    const char* name;        // lang key such as "itemGroup.name.planks", or "" (anonymous)
    CreativeItemDef icon;    // networkId 0 = no icon
    uint32_t firstItem;      // this group's items are kCreativeItems[firstItem .. firstItem+itemCount)
    uint32_t itemCount;
};

extern const unsigned char kCreativeNbtBlob[];
extern const CreativeItemDef kCreativeItems[];
extern const size_t kCreativeItemCount;
extern const CreativeGroupDef kCreativeGroups[];
extern const size_t kCreativeGroupCount;
extern const char* const kStatelessBlockNames[];
extern const size_t kStatelessBlockNameCount;

// ---- logic (CreativeItems.cpp) ---------------------------------------------

// Items that carry user-data NBT (enchanted books, banners, fireworks...) are
// left out of the menu unless LB_CREATIVE_NBT=1 is set in the environment,
// because their NBT encoding has not been verified against a real client yet.
// Enchanted books are the exception: they are listed unless LB_CREATIVE_NBT=0.
bool creativeNbtEnabled();

struct CreativeMenuEntry {
    const CreativeItemDef* item;
    uint32_t sourceGroup;    // index into kCreativeGroups
    uint32_t sentGroup;      // group index as sent to the client (empty groups are dropped)
};

// Exactly what CreativeContent sends, in order. Creative Net Id == index + 1.
const std::vector<CreativeMenuEntry>& creativeMenuEntries();
// kCreativeGroups indices of the groups that are actually sent, in order.
const std::vector<uint32_t>& creativeMenuGroups();

const CreativeItemDef* creativeItemByNetId(uint32_t netId);        // 1-based; nullptr if invalid
const CreativeItemDef* creativeItemByName(const std::string& name); // first menu entry of that name
bool isStatelessBlockItem(const std::string& name);                 // plain full block, placeable by name

// First creative entry whose block runtime id equals `hash` (exact variant, e.g. for pick-block); nullptr if none.
const CreativeItemDef* creativeItemByBlockHash(int32_t hash);

// Diagnostic lever for blank creative icons. Returns the block runtime id that is put on the wire for `it`.
// Normally that is it.blockRuntimeId. If the environment variable LB_CREATIVE_BLOCKID_ZERO is "all", or a
// comma separated list containing the item (with or without "minecraft:", e.g. "netherrack,podzol"), 0 is sent
// instead. Use it to test whether a blank slot is caused by a block hash the client does not know.
int32_t creativeWireBlockId(const CreativeItemDef& it);
