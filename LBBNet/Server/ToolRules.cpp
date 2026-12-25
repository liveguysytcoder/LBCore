#include "ToolRules.h"
#include "ItemRules.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <set>

using namespace std;

namespace toolrules {
namespace {

string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool has(const string& s, const char* part) { return s.find(part) != string::npos; }
bool ends(const string& s, const char* suf) { const size_t n = strlen(suf); return s.size() >= n && s.compare(s.size() - n, n, suf) == 0; }
bool starts(const string& s, const char* p) { return s.rfind(p, 0) == 0; }
bool in(const string& s, initializer_list<const char*> list) { for (const char* e : list) if (s == e) return true; return false; }
bool anyOf(const string& s, initializer_list<const char*> parts) { for (const char* e : parts) if (has(s, e)) return true; return false; }

Block B(float hardness, Kind tool = Kind::None, int minTier = 0) { Block b; b.hardness = hardness; b.tool = tool; b.minTier = minTier; return b; }
Block pick(float h, int tier = 1) { return B(h, Kind::Pickaxe, tier); }

bool woodType(const string& s) {
    for (const char* w : {"oak_", "spruce_", "birch_", "jungle_", "acacia_", "dark_oak_", "darkoak_", "mangrove_", "cherry_",
                          "pale_oak_", "poplar_", "crimson_", "warped_", "bamboo_", "wooden_"})
        if (starts(s, w) || (starts(s, "stripped_") && starts(s.substr(9), w))) return true;
    return false;
}

// The order matters: special names first, then families.
Block classify(const string& s) {
    // ---- unbreakable ----
    if (in(s, {"bedrock", "barrier", "structure_block", "jigsaw", "end_portal", "end_portal_frame", "end_gateway", "portal",
               "reinforced_deepslate", "allow", "deny", "border_block", "moving_block", "invisible_bedrock"}) ||
        has(s, "command_block") || starts(s, "light_block")) return B(-1);
    if (in(s, {"air", "water", "flowing_water", "lava", "flowing_lava", "bubble_column", "structure_void"})) return B(0);

    // ---- leaves, plants and other small things ----
    if (ends(s, "leaves") || s == "leaves2" || s == "azalea_leaves_flowered") return B(0.2f, Kind::Hoe);
    if (in(s, {"web", "cobweb"})) return B(4.0f, Kind::Sword, 1);
    if (in(s, {"vine", "glow_lichen"})) return B(0.2f, Kind::Axe);
    if (has(s, "amethyst_bud") || in(s, {"amethyst_cluster", "amethyst_block", "budding_amethyst"})) return pick(1.5f, 0);
    if (in(s, {"moss_carpet", "pale_moss_carpet"})) return B(0.1f, Kind::Hoe);
    if (in(s, {"moss_block", "pale_moss_block"})) return B(0.1f, Kind::Hoe);
    if (s == "sculk") return B(0.2f, Kind::Hoe);
    if (s == "sculk_catalyst" || s == "sculk_shrieker") return B(3.0f, Kind::Hoe);
    if (has(s, "sculk_sensor")) return B(1.5f, Kind::Hoe);
    if (s == "sculk_vein") return B(0.2f, Kind::Hoe);
    if (in(s, {"nether_wart_block", "warped_wart_block", "shroomlight"})) return B(1.0f, Kind::Hoe);
    if (in(s, {"hay_block", "dried_kelp_block", "target"})) return B(0.5f, Kind::Hoe);
    if (s == "sponge" || s == "wet_sponge") return B(0.6f, Kind::Hoe);

    if (starts(s, "cave_vines") || in(s, {"pale_hanging_moss", "small_dripleaf_block", "decorated_pot", "dried_ghast"})) return B(0);
    if (s == "big_dripleaf") return B(0.1f, Kind::Axe);
    if (s == "chorus_plant" || s == "chorus_flower") return B(0.4f, Kind::Axe);
    if (s == "creaking_heart") return B(10.0f, Kind::Axe);
    if (s == "packed_mud") return B(1.0f, Kind::Pickaxe);

    // ---- soft ground (shovel) ----
    if (s == "snow_layer") return B(0.1f, Kind::Shovel, 1);
    if (s == "snow") return B(0.2f, Kind::Shovel, 1);
    if (s == "powder_snow") return B(0.25f);
    if (s == "suspicious_sand" || s == "suspicious_gravel") return B(0.25f, Kind::Shovel);
    if (in(s, {"sand", "red_sand", "dirt", "coarse_dirt", "rooted_dirt", "dirt_with_roots", "podzol", "mud", "soul_sand", "soul_soil"}) ||
        has(s, "concrete_powder") || has(s, "concretepowder")) return B(0.5f, Kind::Shovel);
    if (in(s, {"gravel", "clay", "grass_block", "grass", "mycelium", "farmland"})) return B(0.6f, Kind::Shovel);
    if (s == "grass_path" || s == "dirt_path") return B(0.65f, Kind::Shovel);
    if (s == "muddy_mangrove_roots") return B(0.7f, Kind::Shovel);
    if (s == "mangrove_roots") return B(0.7f, Kind::Axe);

    // instant: flowers, crops, saplings, torches, redstone parts, ...
    if (in(s, {"short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "double_plant", "deadbush", "dead_bush", "dandelion",
               "poppy", "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose",
               "torchflower", "torchflower_crop", "pitcher_crop", "pitcher_plant", "yellow_flower", "red_flower", "sunflower", "lilac",
               "rose_bush", "peony", "pink_petals", "brown_mushroom", "red_mushroom", "sugar_cane", "reeds", "redstone_wire",
               "trip_wire", "tripWire", "tripwire", "tripwire_hook", "wheat", "carrots", "potatoes", "beetroot", "nether_wart",
               "seagrass", "kelp", "sweet_berry_bush", "bamboo_sapling", "tnt", "underwater_tnt", "fire", "soul_fire", "slime",
               "slime_block", "honey_block", "end_rod", "flower_pot", "scaffolding", "waterlily", "lily_pad", "spore_blossom",
               "azalea", "flowering_azalea", "frog_spawn", "hanging_roots", "nether_sprouts", "crimson_roots", "warped_roots",
               "crimson_fungus", "warped_fungus", "weeping_vines", "twisting_vines", "bush", "firefly_bush", "wildflowers",
               "leaf_litter", "cactus_flower", "short_dry_grass", "tall_dry_grass", "closed_eyeblossom", "open_eyeblossom",
               "sea_pickle", "melon_stem", "pumpkin_stem", "golden_dandelion", "resin_clump"}) ||
        has(s, "sapling") || has(s, "tulip") || has(s, "torch") || has(s, "propagule") || has(s, "repeater") || has(s, "comparator") ||
        (has(s, "coral") && !has(s, "coral_block"))) return B(0);

    if (has(s, "carpet")) return B(0.1f);
    if (has(s, "candle")) return B(0.1f);
    if (ends(s, "wool")) return B(0.8f);
    if (s == "beacon") return B(3.0f);
    if (has(s, "glass") || in(s, {"glowstone", "sea_lantern", "redstone_lamp", "lit_redstone_lamp"}) || has(s, "froglight")) return B(0.3f);
    if (s == "blue_ice") return B(2.8f, Kind::Pickaxe);
    if (has(s, "ice") && (s == "ice" || ends(s, "_ice"))) return B(0.5f, Kind::Pickaxe);
    if (s == "cactus") return B(0.4f);
    if (s == "cake" || ends(s, "_cake")) return B(0.5f);
    if (s == "bed") return B(0.2f);
    if (s == "dragon_egg") return B(3.0f);
    if (s == "turtle_egg" || s == "sniffer_egg") return B(0.5f);
    if (s == "cocoa") return B(0.2f, Kind::Axe);
    if (ends(s, "_skull") || ends(s, "_head")) if (!has(s, "piston")) return B(1.0f);
    if (s == "skull") return B(1.0f);
    if (s == "honeycomb_block") return B(0.6f);
    if (s == "resin_block") return B(0);

    // ---- ores and storage blocks ----
    if (has(s, "_ore")) {
        const int tier = has(s, "coal") || has(s, "quartz") || has(s, "nether_gold") ? 1
                         : has(s, "iron") || has(s, "copper") || has(s, "lapis") ? 2 : 3;
        return pick(starts(s, "deepslate_") || starts(s, "lit_deepslate_") ? 4.5f : 3.0f, tier);
    }
    if (s == "ancient_debris") return pick(30.0f, 4);
    if (s == "netherite_block" || s == "obsidian" || s == "crying_obsidian" || s == "respawn_anchor") return pick(50.0f, 4);
    if (s == "glowingobsidian") return pick(10.0f, 4);
    if (s == "ender_chest") return pick(22.5f);
    if (s == "coal_block") return pick(5.0f);
    if (s == "iron_block" || s == "raw_iron_block" || s == "raw_copper_block") return pick(5.0f, 2);
    if (s == "lapis_block") return pick(3.0f, 2);
    if (s == "gold_block") return pick(3.0f, 3);
    if (s == "diamond_block" || s == "emerald_block" || s == "raw_gold_block") return pick(5.0f, 3);
    if (s == "redstone_block") return pick(5.0f);
    if (has(s, "lightning_rod")) return pick(3.0f, 2);
    if (has(s, "copper")) return pick(has(s, "lantern") ? 3.5f : has(s, "bars") || has(s, "chain") ? 5.0f : 3.0f, has(s, "torch") ? 0 : 2);
    if (s == "heavy_core") return pick(10.0f);
    if (s == "trial_spawner" || s == "vault") return B(50.0f);
    if (s == "mob_spawner" || s == "monster_spawner") return pick(5.0f);
    if (s == "enchanting_table") return pick(5.0f);
    if (s == "conduit") return pick(3.0f, 0);
    if (s == "crafter") return pick(1.5f);

    // ---- metal and machines ----
    if (has(s, "anvil") || in(s, {"iron_bars", "iron_door", "iron_trapdoor", "iron_chain", "chain", "bell"})) return pick(5.0f);
    if (in(s, {"furnace", "lit_furnace", "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker", "stonecutter",
               "stonecutter_block", "dispenser", "dropper", "lodestone"})) return pick(3.5f);
    if (s == "lantern" || s == "soul_lantern") return pick(3.5f);
    if (s == "observer" || s == "hopper") return pick(3.0f);
    if (s == "cauldron" || s == "grindstone") return pick(2.0f);
    if (s == "brewing_stand") return pick(0.5f);
    if (has(s, "piston")) return pick(1.5f, 0);
    if (s == "rail" || ends(s, "_rail")) return pick(0.7f, 0);
    if (s == "lever") return B(0.5f);

    // ---- mushrooms, pumpkins, bamboo ----
    if (in(s, {"brown_mushroom_block", "red_mushroom_block", "mushroom_stem"})) return B(0.2f, Kind::Axe);
    if (in(s, {"pumpkin", "carved_pumpkin", "lit_pumpkin", "melon_block", "melon"})) return B(1.0f, Kind::Axe);
    if (s == "bamboo") return B(1.0f, Kind::Axe);

    // ---- wooden things (before the stone families: oak_stairs, oak_slab, ... are wood) ----
    if (in(s, {"crafting_table", "cartography_table", "fletching_table", "smithing_table", "loom", "lectern"})) return B(2.5f, Kind::Axe);
    if (in(s, {"chest", "trapped_chest", "barrel"})) return B(2.5f, Kind::Axe);
    if (s == "bookshelf" || s == "chiseled_bookshelf") return B(1.5f, Kind::Axe);
    if (ends(s, "_shelf")) return B(2.0f, Kind::Axe);
    if (s == "jukebox") return B(2.0f, Kind::Axe);
    if (s == "noteblock") return B(0.8f, Kind::Axe);
    if (s == "beehive") return B(0.6f, Kind::Axe);
    if (s == "bee_nest") return B(0.3f, Kind::Axe);
    if (s == "composter") return B(0.6f, Kind::Axe);
    if (s == "ladder") return B(0.4f, Kind::Axe);
    if (has(s, "daylight_detector")) return B(0.2f, Kind::Axe);
    if (s == "campfire" || s == "soul_campfire") return B(2.0f, Kind::Axe);
    if (has(s, "banner")) return B(1.0f, Kind::Axe);
    if (ends(s, "_sign")) return B(1.0f, Kind::Axe);
    if (in(s, {"trapdoor", "fence_gate"})) return B(s == "trapdoor" ? 3.0f : 2.0f, Kind::Axe);
    if (woodType(s) && !ends(s, "_nylium")) {
        if (ends(s, "_button") || ends(s, "_pressure_plate")) return B(0.5f, Kind::Axe);
        if (ends(s, "door")) return B(3.0f, Kind::Axe);          // doors and trapdoors
        return B(2.0f, Kind::Axe);                               // planks, logs, stems, slabs, stairs, fences, ...
    }
    if (ends(s, "_log") || ends(s, "_wood") || ends(s, "_planks") || ends(s, "_hyphae") || in(s, {"log", "log2", "planks", "fence"}))
        return B(2.0f, Kind::Axe);

    // ---- stone and the rest of the pickaxe blocks ----
    if (ends(s, "_button")) return B(0.5f, Kind::Pickaxe);
    if (ends(s, "_pressure_plate")) return pick(0.5f);
    if (has(s, "shulker_box")) return B(2.0f, Kind::Pickaxe);
    if (s == "netherrack" || has(s, "nylium")) return pick(0.4f);
    if (s == "magma" || s == "magma_block") return pick(0.5f);
    if (s == "calcite") return pick(0.75f);
    if (s == "bone_block") return pick(2.0f);
    if (has(s, "glazed_terracotta")) return pick(1.4f);
    if (has(s, "terracotta") || has(s, "hardened_clay")) return pick(1.25f);
    if (ends(s, "concrete")) return pick(1.8f);
    if (has(s, "coral_block")) return pick(1.5f);
    if (has(s, "infested_")) return B(0.75f, Kind::Pickaxe);
    if (has(s, "deepslate")) return pick(s == "deepslate" || has(s, "infested") ? 3.0f : 3.5f);
    if (s == "smooth_basalt" || has(s, "basalt")) return pick(1.25f);
    if (has(s, "polished_blackstone")) return pick(2.0f);
    if (has(s, "blackstone")) return pick(1.5f);
    if (has(s, "end_stone") || has(s, "end_brick")) return pick(3.0f);
    const bool slab = has(s, "slab");
    if (has(s, "sandstone")) return pick(starts(s, "smooth_") || slab ? 2.0f : 0.8f);
    if (s == "quartz_block" || s == "chiseled_quartz_block" || s == "quartz_pillar") return pick(0.8f);
    if (slab || has(s, "cobble") || has(s, "smooth_") || has(s, "nether_brick") || s == "brick_block" || s == "bricks" ||
        starts(s, "brick_")) return pick(2.0f);
    if (s == "frame" || s == "glow_frame") return B(0);
    if (anyOf(s, {"stone", "granite", "diorite", "andesite", "tuff", "prismarine", "quartz", "purpur", "brick", "stairs", "_wall", "cinnabar", "sulfur", "calcite"}))
        return pick(1.5f);

    Block unknown;
    unknown.known = false;
    return unknown;
}

int tierOf(const string& n, float& speed) {
    static const struct { const char* prefix; int tier; float speed; } kTiers[] = {
        {"wooden_", 1, 2}, {"golden_", 1, 12}, {"stone_", 2, 4}, {"copper_", 2, 5},
        {"iron_", 3, 6},   {"diamond_", 4, 8}, {"netherite_", 4, 9}};
    for (const auto& t : kTiers) if (starts(n, t.prefix)) { speed = t.speed; return t.tier; }
    speed = 1.0f;
    return 0;
}

// Speed of `item` on `block`: 1 unless the item is the right kind of thing for it.
float speedOn(const string& block, const Block& info, const Tool& t) {
    switch (t.kind) {
        case Kind::Shears:
            if (block == "web" || block == "cobweb" || has(block, "leaves")) return 15.0f;
            if (ends(block, "wool")) return 5.0f;
            if (block == "vine" || block == "glow_lichen") return 2.0f;
            return 1.0f;
        case Kind::Sword:
            if (block == "web" || block == "cobweb") return 15.0f;
            if (has(block, "leaves") || block == "vine" || block == "cocoa" || has(block, "pumpkin") || has(block, "melon_block")) return 1.5f;
            return 1.0f;
        case Kind::Pickaxe: case Kind::Axe: case Kind::Shovel: case Kind::Hoe:
            return info.tool == t.kind ? t.speed : 1.0f;
        default: return 1.0f;
    }
}

}  // namespace

Tool toolInfo(const string& itemName) {
    const string n = bare(itemName);
    Tool t;
    if (n == "shears") { t.kind = Kind::Shears; return t; }
    if (n == "trident") { t.kind = Kind::Trident; return t; }
    if (n == "mace") { t.kind = Kind::Mace; return t; }
    static const struct { const char* suffix; Kind kind; } kKinds[] = {
        {"_sword", Kind::Sword}, {"_pickaxe", Kind::Pickaxe}, {"_axe", Kind::Axe},
        {"_shovel", Kind::Shovel}, {"_hoe", Kind::Hoe}, {"_spear", Kind::Spear}};
    for (const auto& k : kKinds) {
        if (!ends(n, k.suffix)) continue;
        float speed = 1.0f;
        const int tier = tierOf(n, speed);
        if (tier) { t.kind = k.kind; t.tier = tier; t.speed = speed; }
        break;
    }
    return t;
}

Block blockInfo(const string& blockName) {
    const string s = bare(blockName);
    const Block b = classify(s);
    if (!b.known) {
        static set<string> logged;
        if (logged.size() < 200 && logged.insert(s).second)
            cout << "[Tools] no mining data for " << blockName << ": hardness 1.5, any tool\n";
    }
    return b;
}

bool canHarvest(const string& blockName, const string& itemName) {
    const Block b = blockInfo(blockName);
    if (b.hardness < 0) return false;
    if (b.minTier == 0) return true;
    const Tool t = toolInfo(itemName);
    const string s = bare(blockName);
    if (s == "web" || s == "cobweb") return t.kind == Kind::Sword || t.kind == Kind::Shears;
    return t.kind == b.tool && t.tier >= b.minTier;
}

int breakTicks(const string& blockName, const string& itemName, int efficiency) {
    const Block b = blockInfo(blockName);
    if (b.hardness < 0) return 1000000;
    if (b.hardness == 0) return 1;
    float speed = speedOn(bare(blockName), b, toolInfo(itemName));
    if (speed > 1.0f && efficiency > 0) speed += float(efficiency) * efficiency + 1.0f;
    const float divisor = canHarvest(blockName, itemName) ? 30.0f : 100.0f;
    if (speed / b.hardness / divisor >= 1.0f) return 1;
    return max(1, int(ceil(b.hardness * divisor / speed - 0.001f)));
}

int enchantLevel(const ClientState::ItemStackSlot& s, int enchantId) {
    if (s.count == 0 || s.nbt.empty()) return 0;
    for (const itemrules::Ench& e : itemrules::enchants(s.nbt))
        if (e.id == enchantId) return max(0, min(e.lvl, 255));
    return 0;
}

float attackDamage(const string& itemName) {
    const Tool t = toolInfo(itemName);
    if (t.kind == Kind::Trident) return 9.0f;
    if (t.kind == Kind::Mace) return 6.0f;
    if (t.tier == 0) return 1.0f;
    // Bedrock: wood and gold are equal, copper equals stone; netherite is one above diamond.
    const string n = bare(itemName);
    const float step = starts(n, "netherite_") ? 4.0f : t.tier == 4 ? 3.0f : t.tier == 3 ? 2.0f : t.tier == 2 ? 1.0f : 0.0f;
    switch (t.kind) {
        case Kind::Sword:   return 5.0f + step;
        case Kind::Axe:     return 4.0f + step;
        case Kind::Pickaxe: return 3.0f + step;
        case Kind::Hoe:     return 3.0f + step;
        case Kind::Shovel:  return 2.0f + step;
        case Kind::Spear:   return 2.0f + step;
        default:            return 1.0f;
    }
}

int breakWear(const string& itemName, float hardness) {
    const Tool t = toolInfo(itemName);
    if (itemrules::maxDurability(itemName) == 0 || hardness < 0) return 0;
    if (t.kind == Kind::Shears) return 1;                       // shears wear on plants too
    if (hardness == 0) return 0;
    switch (t.kind) {
        case Kind::Pickaxe: case Kind::Axe: case Kind::Shovel: case Kind::Hoe: return 1;
        case Kind::Sword: case Kind::Trident: case Kind::Spear: case Kind::Mace: return 2;
        default: return 0;
    }
}

int attackWear(const string& itemName) {
    if (itemrules::maxDurability(itemName) == 0) return 0;
    switch (toolInfo(itemName).kind) {
        case Kind::Sword: case Kind::Trident: case Kind::Spear: case Kind::Mace: return 1;
        case Kind::Pickaxe: case Kind::Axe: case Kind::Shovel: case Kind::Hoe: return 2;
        default: return 0;
    }
}

bool applyWear(ClientState::ItemStackSlot& s, int amount, int (*roll)(int n)) {
    if (s.count == 0 || amount <= 0) return false;
    const int limit = itemrules::maxDurability(s.name);
    if (limit <= 0 || itemrules::nbtInt(s.nbt, "Unbreakable", 0) != 0) return false;
    const int unbreaking = enchantLevel(s, kUnbreaking);
    int taken = 0;
    for (int i = 0; i < amount; i++)
        if (unbreaking == 0 || roll(unbreaking + 1) == 0) taken++;
    if (taken == 0) return false;
    const int damage = itemrules::damageOf(s) + taken;
    if (damage >= limit) { s = ClientState::ItemStackSlot(); return true; }
    itemrules::setDamage(s, damage);
    return false;
}

}  // namespace toolrules
