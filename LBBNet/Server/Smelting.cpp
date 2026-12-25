#include "Smelting.h"
#include <map>
#include <set>

using namespace std;

namespace smelting {

namespace {

constexpr unsigned char F = 1, B = 2, S = 4;

const char* kWoods[] = {"oak", "spruce", "birch", "jungle", "acacia", "dark_oak", "mangrove", "cherry", "pale_oak"};
const char* kColors[] = {"white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray", "light_gray",
                         "cyan", "purple", "blue", "brown", "green", "red", "black"};

vector<Recipe> build() {
    vector<Recipe> r;
    auto add = [&](const string& in, const string& out, float xp, unsigned char kinds) { r.push_back({"minecraft:" + in, "minecraft:" + out, xp, kinds}); };

    // Ores and raw metals: furnace and blast furnace.
    const struct { const char* in; const char* out; float xp; } kOres[] = {
        {"coal_ore", "coal", 0.1f}, {"deepslate_coal_ore", "coal", 0.1f},
        {"iron_ore", "iron_ingot", 0.7f}, {"deepslate_iron_ore", "iron_ingot", 0.7f}, {"raw_iron", "iron_ingot", 0.7f},
        {"copper_ore", "copper_ingot", 0.7f}, {"deepslate_copper_ore", "copper_ingot", 0.7f}, {"raw_copper", "copper_ingot", 0.7f},
        {"gold_ore", "gold_ingot", 1.0f}, {"deepslate_gold_ore", "gold_ingot", 1.0f}, {"nether_gold_ore", "gold_ingot", 1.0f},
        {"raw_gold", "gold_ingot", 1.0f},
        {"diamond_ore", "diamond", 1.0f}, {"deepslate_diamond_ore", "diamond", 1.0f},
        {"lapis_ore", "lapis_lazuli", 0.2f}, {"deepslate_lapis_ore", "lapis_lazuli", 0.2f},
        {"redstone_ore", "redstone", 0.7f}, {"deepslate_redstone_ore", "redstone", 0.7f},
        {"emerald_ore", "emerald", 1.0f}, {"deepslate_emerald_ore", "emerald", 1.0f},
        {"quartz_ore", "quartz", 0.2f}, {"ancient_debris", "netherite_scrap", 2.0f},
    };
    for (const auto& o : kOres) add(o.in, o.out, o.xp, F | B);

    // Iron and gold tools and armor melt down to nuggets.
    for (const char* part : {"pickaxe", "axe", "shovel", "hoe", "sword", "helmet", "chestplate", "leggings", "boots", "horse_armor"}) {
        const string p = part;
        if (p != "horse_armor") { add("iron_" + p, "iron_nugget", 0.1f, F | B); add("golden_" + p, "gold_nugget", 0.1f, F | B); }
        else { add("iron_horse_armor", "iron_nugget", 0.1f, F | B); add("golden_horse_armor", "gold_nugget", 0.1f, F | B); }
    }
    for (const char* part : {"helmet", "chestplate", "leggings", "boots"}) add(string("chainmail_") + part, "iron_nugget", 0.1f, F | B);

    // Food: furnace and smoker.
    const struct { const char* in; const char* out; float xp; } kFood[] = {
        {"beef", "cooked_beef", 0.35f}, {"porkchop", "cooked_porkchop", 0.35f}, {"mutton", "cooked_mutton", 0.35f},
        {"chicken", "cooked_chicken", 0.35f}, {"rabbit", "cooked_rabbit", 0.35f}, {"cod", "cooked_cod", 0.35f},
        {"salmon", "cooked_salmon", 0.35f}, {"potato", "baked_potato", 0.35f}, {"kelp", "dried_kelp", 0.1f},
    };
    for (const auto& f : kFood) add(f.in, f.out, f.xp, F | S);

    // Furnace only.
    const struct { const char* in; const char* out; float xp; } kOther[] = {
        {"sand", "glass", 0.1f}, {"red_sand", "glass", 0.1f}, {"cobblestone", "stone", 0.1f}, {"stone", "smooth_stone", 0.1f},
        {"sandstone", "smooth_sandstone", 0.1f}, {"red_sandstone", "smooth_red_sandstone", 0.1f}, {"quartz_block", "smooth_quartz", 0.1f},
        {"clay_ball", "brick", 0.3f}, {"clay", "hardened_clay", 0.35f}, {"netherrack", "netherbrick", 0.1f},
        {"nether_brick", "cracked_nether_bricks", 0.1f},
        {"cobbled_deepslate", "deepslate", 0.1f}, {"basalt", "smooth_basalt", 0.1f}, {"cactus", "green_dye", 1.0f},
        {"sea_pickle", "lime_dye", 0.1f}, {"chorus_fruit", "popped_chorus_fruit", 0.1f},
        {"polished_blackstone_bricks", "cracked_polished_blackstone_bricks", 0.1f},
        {"deepslate_bricks", "cracked_deepslate_bricks", 0.1f}, {"deepslate_tiles", "cracked_deepslate_tiles", 0.1f},
    };
    for (const auto& o : kOther) add(o.in, o.out, o.xp, F);

    // Charcoal from every overworld log and wood (not nether stems).
    for (const char* w : kWoods) {
        const string wood = w;
        add(wood + "_log", "charcoal", 0.15f, F);
        add(wood + "_wood", "charcoal", 0.15f, F);
        add("stripped_" + wood + "_log", "charcoal", 0.15f, F);
        add("stripped_" + wood + "_wood", "charcoal", 0.15f, F);
    }

    // Terracotta -> glazed terracotta.
    for (const char* c : kColors) add(string(c) + "_terracotta", string(string(c) == "light_gray" ? "silver" : c) + "_glazed_terracotta", 0.1f, F);   // Bedrock calls light gray "silver"
    return r;
}

// The recipes by input name; built on first use.
const map<string, vector<const Recipe*>>& index() {
    static const vector<Recipe> recipes = build();
    static const map<string, vector<const Recipe*>> idx = [] {
        map<string, vector<const Recipe*>> m;
        for (const Recipe& r : recipes) m[r.in].push_back(&r);
        return m;
    }();
    return idx;
}

bool endsWith(const string& s, const char* t) { const string u = t; return s.size() >= u.size() && s.compare(s.size() - u.size(), u.size(), t) == 0; }
bool startsWith(const string& s, const char* t) { return s.compare(0, string(t).size(), t) == 0; }

string bare(const string& name) { return startsWith(name, "minecraft:") ? name.substr(10) : name; }

// "oak_planks" -> "oak": the wood of an overworld wooden item, "" for anything else (nether wood does not burn).
string woodOf(const string& n) {
    for (const char* w : kWoods) if (startsWith(n, (string(w) + "_").c_str())) return w;
    if (startsWith(n, "bamboo_")) return "bamboo";
    if (startsWith(n, "wooden_")) return "wooden";
    return "";
}

}  // namespace

const vector<Recipe>& all() {
    static const vector<Recipe> v = [] {
        vector<Recipe> out;
        for (const auto& e : index()) for (const Recipe* r : e.second) out.push_back(*r);
        return out;
    }();
    return v;
}

const Recipe* find(const string& itemName, Kind kind) {
    const auto& idx = index();
    auto it = idx.find(itemName);
    if (it == idx.end()) return nullptr;
    const unsigned char bit = kind == Kind::Furnace ? F : kind == Kind::Blast ? B : S;
    for (const Recipe* r : it->second) if (r->kinds & bit) return r;
    return nullptr;
}

int cookTicks(Kind kind) { return kind == Kind::Furnace ? 200 : 100; }

int fuelTicks(const string& itemName) {
    const string n = bare(itemName);
    static const map<string, int> kExact = {
        {"lava_bucket", 20000}, {"coal_block", 16000}, {"dried_kelp_block", 4001}, {"blaze_rod", 2400}, {"coal", 1600},
        {"charcoal", 1600}, {"stick", 100}, {"bowl", 200}, {"bamboo", 50}, {"scaffolding", 50}, {"bamboo_mosaic", 300},
        {"bookshelf", 300}, {"chiseled_bookshelf", 300}, {"chest", 300}, {"trapped_chest", 300}, {"crafting_table", 300},
        {"barrel", 300}, {"jukebox", 300}, {"noteblock", 300}, {"note_block", 300}, {"lectern", 300}, {"loom", 300},
        {"cartography_table", 300}, {"fletching_table", 300}, {"smithing_table", 300}, {"composter", 300},
        {"daylight_detector", 300}, {"bow", 300}, {"crossbow", 300}, {"fishing_rod", 300}, {"ladder", 300},
        {"mangrove_roots", 300}, {"wooden_door", 200}, {"banner", 300},
    };
    auto e = kExact.find(n);
    if (e != kExact.end()) return e->second;
    if (endsWith(n, "_wool")) return 100;
    if (endsWith(n, "_carpet") && !startsWith(n, "moss_")) return 67;
    if (endsWith(n, "_banner")) return 300;
    if (endsWith(n, "_sapling") || endsWith(n, "_propagule")) return 100;
    if (endsWith(n, "_boat") || endsWith(n, "_chest_boat") || endsWith(n, "_raft") || endsWith(n, "_chest_raft")) return woodOf(n).empty() ? 0 : 1200;

    const string wood = woodOf(n);
    if (wood.empty()) return 0;
    const string rest = n.substr(wood.size() + 1);
    if (wood == "wooden") {                                   // wooden_sword, wooden_pickaxe, ...
        for (const char* t : {"sword", "pickaxe", "axe", "shovel", "hoe"}) if (rest == t) return 200;
        if (rest == "door") return 200;
        if (rest == "slab") return 150;
        if (rest == "button") return 100;
        if (rest == "pressure_plate") return 300;
        return 0;
    }
    if (rest == "planks" || rest == "log" || rest == "wood" || rest == "mosaic") return 300;
    if (startsWith(rest, "stripped_")) return 300;
    if (rest == "slab" || rest == "mosaic_slab") return 150;
    if (rest == "stairs" || rest == "fence" || rest == "fence_gate" || rest == "trapdoor" || rest == "pressure_plate" || rest == "mosaic_stairs") return 300;
    if (rest == "door" || rest == "sign") return 200;
    if (rest == "hanging_sign") return 800;
    if (rest == "button") return 100;
    return 0;
}

const char* fuelRemainder(const string& itemName) {
    return bare(itemName) == "lava_bucket" ? "minecraft:bucket" : nullptr;
}

}  // namespace smelting
