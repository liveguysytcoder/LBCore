#include "BlockDrops.h"
#include "CreativeItemData.h"
#include "ItemLookup.h"
#include <cstring>
#include <map>
#include <random>
#include <set>

namespace {

struct Rule { const char* item; int minCount; int maxCount; };

const set<string>& noDrops() {
    static const set<string> s = {
        "air", "bedrock", "water", "flowing_water", "lava", "flowing_lava", "fire", "soul_fire",
        "glass", "glass_pane", "ice", "frosted_ice", "short_grass", "tall_grass", "fern", "large_fern",
        "vine", "sculk_vein", "spawner", "mob_spawner", "barrier", "structure_void", "light_block",
        "command_block", "chain_command_block", "repeating_command_block", "structure_block",
        "reinforced_deepslate", "end_portal_frame", "end_portal", "portal", "moving_block",
        "snow_layer", "web", "cobweb", "budding_amethyst", "dead_bush", "deadbush",
    };
    return s;
}

const map<string, Rule>& specialDrops() {
    static const map<string, Rule> m = {
        {"grass_block", {"minecraft:dirt", 1, 1}},        {"podzol", {"minecraft:dirt", 1, 1}},
        {"mycelium", {"minecraft:dirt", 1, 1}},           {"dirt_path", {"minecraft:dirt", 1, 1}},
        {"grass_path", {"minecraft:dirt", 1, 1}},         {"farmland", {"minecraft:dirt", 1, 1}},
        {"rooted_dirt", {"minecraft:dirt", 1, 1}},        {"dirt_with_roots", {"minecraft:dirt", 1, 1}},
        {"stone", {"minecraft:cobblestone", 1, 1}},       {"deepslate", {"minecraft:cobbled_deepslate", 1, 1}},
        {"coal_ore", {"minecraft:coal", 1, 1}},           {"deepslate_coal_ore", {"minecraft:coal", 1, 1}},
        {"iron_ore", {"minecraft:raw_iron", 1, 1}},       {"deepslate_iron_ore", {"minecraft:raw_iron", 1, 1}},
        {"copper_ore", {"minecraft:raw_copper", 2, 5}},   {"deepslate_copper_ore", {"minecraft:raw_copper", 2, 5}},
        {"gold_ore", {"minecraft:raw_gold", 1, 1}},       {"deepslate_gold_ore", {"minecraft:raw_gold", 1, 1}},
        {"diamond_ore", {"minecraft:diamond", 1, 1}},     {"deepslate_diamond_ore", {"minecraft:diamond", 1, 1}},
        {"emerald_ore", {"minecraft:emerald", 1, 1}},     {"deepslate_emerald_ore", {"minecraft:emerald", 1, 1}},
        {"lapis_ore", {"minecraft:lapis_lazuli", 4, 9}},  {"deepslate_lapis_ore", {"minecraft:lapis_lazuli", 4, 9}},
        {"redstone_ore", {"minecraft:redstone", 4, 5}},   {"lit_redstone_ore", {"minecraft:redstone", 4, 5}},
        {"deepslate_redstone_ore", {"minecraft:redstone", 4, 5}}, {"lit_deepslate_redstone_ore", {"minecraft:redstone", 4, 5}},
        {"nether_gold_ore", {"minecraft:gold_nugget", 2, 6}}, {"quartz_ore", {"minecraft:quartz", 1, 1}},
        {"glowstone", {"minecraft:glowstone_dust", 2, 4}}, {"sea_lantern", {"minecraft:prismarine_crystals", 2, 3}},
        {"bookshelf", {"minecraft:book", 3, 3}},          {"clay", {"minecraft:clay_ball", 4, 4}},
        {"melon_block", {"minecraft:melon_slice", 3, 7}}, {"snow", {"minecraft:snowball", 4, 4}},
    };
    return m;
}

bool endsWith(const string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

int roll(int lo, int hi) {
    static thread_local mt19937 rng{random_device{}()};
    return uniform_int_distribution<int>(lo, hi)(rng);
}

}  // namespace

void blockDrops(const string& blockName, int32_t blockHash, vector<BlockDrop>& out) {
    out.clear();
    const string n = blockName.rfind("minecraft:", 0) == 0 ? blockName.substr(10) : blockName;

    if (noDrops().count(n) || endsWith(n, "_glass") || endsWith(n, "_glass_pane") ||
        endsWith(n, "_leaves") || n == "leaves" || n == "leaves2" || n.rfind("infested_", 0) == 0)
        return;

    auto it = specialDrops().find(n);
    if (it != specialDrops().end()) {
        out.push_back({it->second.item, roll(it->second.minCount, it->second.maxCount)});
        return;
    }

    // Double slabs give two slabs of their kind.
    if (n.find("double_") == 0 && n.find("slab") != string::npos) {
        string slab = "minecraft:" + n.substr(7);
        if (itemIdForName(slab)) { out.push_back({slab, 2}); return; }
    }

    // Exact variant first (stair/slab/wood type ...), then a plain item of the same name.
    if (const CreativeItemDef* d = creativeItemByBlockHash(blockHash)) { out.push_back({d->name, 1}); return; }
    if (itemIdForName(blockName) != 0) { out.push_back({blockName, 1}); return; }
}
