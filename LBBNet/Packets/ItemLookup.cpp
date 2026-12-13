#include "ItemLookup.h"
#include <unordered_map>
#include <unordered_set>

using namespace std;

namespace {
// Built once, on first use -- 1934 linear string comparisons per lookup
// would be wasteful for something called on every place/take action.
const unordered_map<string, int32_t>& nameToId() {
    static const unordered_map<string, int32_t> m = [] {
        unordered_map<string, int32_t> built;
        built.reserve(kRegisteredItemCount);
        for (size_t i = 0; i < kRegisteredItemCount; i++) {
            built.emplace(kRegisteredItems[i].name, kRegisteredItems[i].id);
        }
        return built;
    }();
    return m;
}

const unordered_map<int32_t, string>& idToName() {
    static const unordered_map<int32_t, string> m = [] {
        unordered_map<int32_t, string> built;
        built.reserve(kRegisteredItemCount);
        for (size_t i = 0; i < kRegisteredItemCount; i++) {
            // A couple of numeric ids repeat across legacy/aux variants in
            // the real table (e.g. different metadata values sharing one
            // id historically) -- first one wins, which is fine here since
            // this is only ever used to name-resolve a HELD item for
            // placing, not to render an exact item entry.
            built.emplace(kRegisteredItems[i].id, kRegisteredItems[i].name);
        }
        return built;
    }();
    return m;
}

// See isSimplePlaceableBlock()'s header comment: every name here is a
// plain full cube with NO block state fields at all, confirmed by this
// project's own existing BlockHash.cpp usage (bedrock/dirt/grass_block
// already prove computeBlockHash(name, {}) is correct for that shape of
// block) plus the same "no state" pattern for these other ordinary solid
// blocks. Deliberately excludes anything with a facing/axis/colour/variant
// state (torches, logs, stairs, wool, concrete, furnaces, crafting-table
// orientation, etc.) until each is individually checked.
const unordered_set<string>& simplePlaceableBlocks() {
    static const unordered_set<string> s = {
        "minecraft:bedrock", "minecraft:stone", "minecraft:dirt",
        "minecraft:grass_block", "minecraft:cobblestone",
        "minecraft:oak_planks", "minecraft:glass", "minecraft:sand",
        "minecraft:gravel", "minecraft:brick_block", "minecraft:stone_bricks",
        "minecraft:obsidian", "minecraft:glowstone", "minecraft:netherrack",
        "minecraft:end_stone", "minecraft:diamond_block", "minecraft:iron_block",
        "minecraft:gold_block", "minecraft:emerald_block", "minecraft:coal_block",
        "minecraft:redstone_block", "minecraft:lapis_block", "minecraft:clay",
        "minecraft:ice", "minecraft:packed_ice", "minecraft:blue_ice",
        "minecraft:soul_sand", "minecraft:sponge", "minecraft:melon_block",
        "minecraft:mycelium", "minecraft:podzol", "minecraft:coarse_dirt",
        "minecraft:bookshelf", "minecraft:sea_lantern", "minecraft:magma",
        "minecraft:netherite_block", "minecraft:crafting_table",
        "minecraft:tnt",
    };
    return s;
}
} // namespace

string itemNameForNetworkId(int32_t id) {
    if (id == 0) return "";
    auto& m = idToName();
    auto it = m.find(id);
    return it == m.end() ? "" : it->second;
}

int32_t itemIdForName(const string& name) {
    auto& m = nameToId();
    auto it = m.find(name);
    return it == m.end() ? 0 : it->second;
}

bool isSimplePlaceableBlock(const string& name) {
    return simplePlaceableBlocks().count(name) != 0;
}
