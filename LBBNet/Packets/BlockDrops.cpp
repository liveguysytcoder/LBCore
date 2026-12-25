#include "BlockDrops.h"
#include "CreativeItemData.h"
#include "ItemLookup.h"
#include "../Server/ToolRules.h"
#include <algorithm>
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

// Fortune on ores: one extra full set with probability 2 / (level + 2), shared over 1 .. level extra sets.
int fortuneMultiplier(int level) { return level <= 0 ? 1 : max(0, roll(0, level + 1) - 1) + 1; }

bool isOre(const string& n) { return n.find("_ore") != string::npos; }

// Drops that exist only because of the tool in hand (or the lack of one). True: `out` is final.
bool toolDrops(const string& n, const ClientState::ItemStackSlot& tool, vector<BlockDrop>& out) {
    const string item = tool.count ? tool.name : string();
    const toolrules::Kind kind = toolrules::toolInfo(item).kind;
    if (!toolrules::canHarvest(n, item)) return true;
    if (toolrules::enchantLevel(tool, 16) > 0) {          // Silk Touch: the block itself
        const string self = n.rfind("lit_", 0) == 0 && n.find("redstone_ore") != string::npos ? n.substr(4) : n;
        const bool silk = endsWith(self, "_ore") || endsWith(self, "_leaves") || self.find("glass") != string::npos ||
                          self == "stone" || self == "deepslate" || self == "grass_block" || self == "mycelium" || self == "podzol" ||
                          self == "glowstone" || self == "sea_lantern" || self == "ice" || self == "packed_ice" || self == "blue_ice" ||
                          self == "bookshelf" || self == "clay" || self == "gravel" || self == "melon_block" || self == "ender_chest" ||
                          self == "amethyst_cluster" || self == "sculk" || self == "snow" || self == "web";
        if (silk && itemIdForName("minecraft:" + self)) { out.push_back({"minecraft:" + self, 1}); return true; }
    }
    if (n == "web" || n == "cobweb") {
        out.push_back({kind == toolrules::Kind::Shears ? "minecraft:web" : "minecraft:string", 1});
        return true;
    }
    const bool leaves = endsWith(n, "_leaves") || n == "azalea_leaves_flowered";
    const bool shearable = leaves || n == "vine" || n == "glow_lichen" || n == "short_grass" || n == "fern" || n == "tall_grass" ||
                           n == "large_fern" || n == "dead_bush" || n == "deadbush" || n == "seagrass" || n == "nether_sprouts" ||
                           n == "hanging_roots";
    if (shearable && kind == toolrules::Kind::Shears) {
        if (n == "tall_grass") out.push_back({"minecraft:short_grass", 2});
        else if (n == "large_fern") out.push_back({"minecraft:fern", 2});
        else if (itemIdForName("minecraft:" + n)) out.push_back({"minecraft:" + n, 1});
        return true;
    }
    if (n == "vine" || n == "glow_lichen" || n == "nether_sprouts" || n == "seagrass") return true;   // shears only
    if (n == "snow_layer") { out.push_back({"minecraft:snowball", 1}); return true; }
    const int fortune = toolrules::enchantLevel(tool, toolrules::kFortune);
    if (n == "gravel") {                                  // 10% flint; Fortune I 14%, II 25%, III always
        const int chance = fortune >= 3 ? 100 : fortune == 2 ? 25 : fortune == 1 ? 14 : 10;
        out.push_back({roll(1, 100) <= chance ? "minecraft:flint" : "minecraft:gravel", 1});
        return true;
    }
    if (n == "amethyst_cluster") {
        const bool picked = kind == toolrules::Kind::Pickaxe;
        out.push_back({"minecraft:amethyst_shard", picked ? 4 * fortuneMultiplier(fortune) : 2});
        return true;
    }
    return false;
}

void applyFortune(const string& n, int level, vector<BlockDrop>& out) {
    if (level <= 0 || out.size() != 1) return;
    int& c = out[0].count;
    if (n.find("redstone_ore") != string::npos) c += roll(0, level);
    else if (isOre(n)) c *= fortuneMultiplier(level);
    else if (n == "glowstone") c = min(4, c + roll(0, level));
    else if (n == "sea_lantern") c = min(5, c + roll(0, level));
    else if (n == "melon_block") c = min(9, c + roll(0, level));
}

}  // namespace

void blockDrops(const string& blockName, int32_t blockHash, vector<BlockDrop>& out, const ClientState::ItemStackSlot* tool) {
    out.clear();
    const string n = blockName.rfind("minecraft:", 0) == 0 ? blockName.substr(10) : blockName;
    if (tool && toolDrops(n, *tool, out)) return;

    if (noDrops().count(n) || endsWith(n, "_glass") || endsWith(n, "_glass_pane") ||
        endsWith(n, "_leaves") || n == "leaves" || n == "leaves2" || n.rfind("infested_", 0) == 0)
        return;

    auto it = specialDrops().find(n);
    if (it != specialDrops().end()) {
        out.push_back({it->second.item, roll(it->second.minCount, it->second.maxCount)});
        if (tool) applyFortune(n, toolrules::enchantLevel(*tool, toolrules::kFortune), out);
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
