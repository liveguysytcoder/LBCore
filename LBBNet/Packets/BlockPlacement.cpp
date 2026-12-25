#include "BlockPlacement.h"
#include "BlockHash.h"
#include "../World/WorldEdits.h"
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace {
enum Layout { L_NONE = -1, L_AXIS, L_HALF, L_CARDINAL, L_FACING, L_DIRECTION, L_STAIRS, L_STAIRS_CARD, L_STAIRS_CORNER, L_COUNT };

typedef vector<pair<string, BlockStateValue>> States;

const char* kAxis[]  = {"y", "x", "z"};
const char* kCard[]  = {"south", "west", "north", "east"};
const char* kHalf[]  = {"bottom", "top"};

States build(Layout l, int v, bool upsideDown) {
    switch (l) {
        case L_AXIS:      return {{"pillar_axis", BlockStateValue::ofString(kAxis[v])}};
        case L_HALF:      return {{"minecraft:vertical_half", BlockStateValue::ofString(kHalf[v])}};
        case L_CARDINAL:  return {{"minecraft:cardinal_direction", BlockStateValue::ofString(kCard[v])}};
        case L_FACING:    return {{"facing_direction", BlockStateValue::ofInt(v)}};
        case L_DIRECTION: return {{"direction", BlockStateValue::ofInt(v)}};
        case L_STAIRS:    return {{"upside_down_bit", BlockStateValue::ofByte(upsideDown)},
                                  {"weirdo_direction", BlockStateValue::ofInt(v)}};
        case L_STAIRS_CARD: return {{"upside_down_bit", BlockStateValue::ofByte(upsideDown)},
                                    {"minecraft:cardinal_direction", BlockStateValue::ofString(kCard[v])}};
        // Current stairs also carry a corner state; "none" is a straight stair.
        case L_STAIRS_CORNER: return {{"upside_down_bit", BlockStateValue::ofByte(upsideDown)},
                                      {"weirdo_direction", BlockStateValue::ofInt(v)},
                                      {"minecraft:corner", BlockStateValue::ofString("none")}};
        default: return {};
    }
}
int valueCount(Layout l) {
    switch (l) {
        case L_AXIS: return 3; case L_HALF: return 2; case L_CARDINAL: return 4;
        case L_FACING: return 6; case L_DIRECTION: return 4; case L_STAIRS: return 4; case L_STAIRS_CARD: return 4; case L_STAIRS_CORNER: return 4;
        default: return 0;
    }
}

// Cached per block name: the layout whose hash reproduces itemHash, and which value that was.
struct Found { Layout layout = L_NONE; };
Found& discover(const string& name, int32_t itemHash) {
    static map<pair<string, int32_t>, Found> cache;
    auto key = make_pair(name, itemHash);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    Found f;
    for (int l = 0; l < L_COUNT && f.layout == L_NONE; l++)
        for (int v = 0; v < valueCount((Layout)l) && f.layout == L_NONE; v++)
            for (int ud = 0; ud < ((l == L_STAIRS || l == L_STAIRS_CARD || l == L_STAIRS_CORNER) ? 2 : 1); ud++)
                if (computeBlockHash(name, build((Layout)l, v, ud)) == itemHash) { f.layout = (Layout)l; break; }
    return cache[key] = f;
}

// Player look direction -> index into kCard (0 south,1 west,2 north,3 east) of the direction the player FACES.
int lookCardinal(float yaw) {
    float y = fmodf(yaw, 360.0f); if (y < 0) y += 360.0f;
    return (int)floorf((y + 45.0f) / 90.0f) & 3;   // 0=+z(south) 1=-x(west) 2=-z(north) 3=+x(east)
}
int opposite(int c) { return (c + 2) & 3; }
// kCard index -> facing_direction numbering (2 north,3 south,4 west,5 east)
int cardToFacing(int c) { static const int m[4] = {3, 4, 2, 5}; return m[c]; }
// kCard index -> stairs weirdo_direction (0 east,1 west,2 south,3 north)
int cardToWeirdo(int c) { static const int m[4] = {2, 1, 3, 0}; return m[c]; }

bool endsWith(const string& s, const char* suf) {
    size_t l = strlen(suf);
    return s.size() >= l && s.compare(s.size() - l, l, suf) == 0;
}

bool upperHalf(const PlaceContext& c) {
    if (c.face == 0) return true;
    if (c.face == 1) return false;
    return c.cy > 0.5f;
}
}  // namespace

int32_t orientedBlockHash(const string& name, int32_t itemHash, const PlaceContext& c) {
    if (itemHash == 0) return computeBlockHash(name, {});
    int look = lookCardinal(c.yaw);
    const int face = c.face >= 0 && c.face <= 5 ? c.face : 1;
    if (endsWith(name, "_button"))           // points away from the clicked face
        return computeBlockHash(name, {{"button_pressed_bit", BlockStateValue::ofByte(0)},
                                       {"facing_direction", BlockStateValue::ofInt(face)}});
    if (name == "minecraft:lever") {
        const string axis = look == 0 || look == 2 ? "north_south" : "east_west";
        static const char* const wall[] = {"north", "south", "west", "east"};
        const string way = face == 0 ? "down_" + axis : face == 1 ? "up_" + axis : string(wall[face - 2]);
        return computeBlockHash(name, {{"lever_direction", BlockStateValue::ofString(way)},
                                       {"open_bit", BlockStateValue::ofByte(0)}});
    }
    Found& f = discover(name, itemHash);
    switch (f.layout) {
        case L_AXIS: {
            int a = (c.face <= 1) ? 0 : (c.face <= 3 ? 2 : 1);   // y / z / x
            return computeBlockHash(name, build(L_AXIS, a, false));
        }
        case L_HALF:
            return computeBlockHash(name, build(L_HALF, upperHalf(c) ? 1 : 0, false));
        case L_CARDINAL:
            return computeBlockHash(name, build(L_CARDINAL, opposite(look), false));   // faces the player
        case L_DIRECTION:
            return computeBlockHash(name, build(L_DIRECTION, opposite(look), false));
        case L_FACING: {
            // Wall/surface attached things (ladder, end rod) use the clicked face; machines face the player.
            bool attach = name.find("ladder") != string::npos || name.find("end_rod") != string::npos ||
                          name.find("lightning_rod") != string::npos;
            int facing;
            if (attach) facing = c.face;
            else if (name.find("piston") != string::npos || name.find("observer") != string::npos ||
                     name.find("dispenser") != string::npos || name.find("dropper") != string::npos) {
                if (c.pitch > 60.0f) facing = 0; else if (c.pitch < -60.0f) facing = 1;     // look down -> faces up? see below
                else facing = cardToFacing(opposite(look));
                // pistons/dispensers face the player: looking down means the front points up.
                if (c.pitch > 60.0f) facing = 1; else if (c.pitch < -60.0f) facing = 0;
            } else facing = cardToFacing(opposite(look));                                   // glazed terracotta etc.
            return computeBlockHash(name, build(L_FACING, facing, false));
        }
        case L_STAIRS:
            return computeBlockHash(name, build(L_STAIRS, cardToWeirdo(look), upperHalf(c)));
        case L_STAIRS_CORNER:
            return computeBlockHash(name, build(L_STAIRS_CORNER, cardToWeirdo(look), upperHalf(c)));
        case L_STAIRS_CARD:
            return computeBlockHash(name, build(L_STAIRS_CARD, look, upperHalf(c)));
        default:
            return itemHash;
    }
}

bool blockIsReplaceable(const string& n) {
    static const char* k[] = {"air", "water", "flowing_water", "lava", "flowing_lava", "short_grass", "tallgrass", "tall_grass",
        "fern", "large_fern", "deadbush", "dead_bush", "snow_layer", "fire", "soul_fire", "vine", "light_block", "seagrass",
        "hanging_roots", "glow_lichen", "sculk_vein", "structure_void", "moving_block"};
    string s = n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n;
    for (const char* e : k) if (s == e) return true;
    return false;
}

bool blockIsPassable(const string& n) {
    string s = n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n;
    if (blockIsReplaceable(n)) return true;
    // Full blocks whose names contain one of the words below (maps are full of them): a mushroom stem, a redstone lamp or
    // ore, mangrove roots, a cake with a candle. They are solid, so a player cannot stand inside them.
    if (s.find("mushroom_stem") != string::npos || s.find("redstone_lamp") != string::npos || s.find("_ore") != string::npos ||
        s.find("mangrove_roots") != string::npos || s.find("candle_cake") != string::npos) return false;
    static const char* contains[] = {"torch", "sapling", "flower", "tulip", "orchid", "allium", "azure_bluet", "cornflower", "poppy",
        "dandelion", "lily", "carpet", "button", "lever", "sign", "rail", "ladder", "banner", "candle", "wire", "pressure_plate",
        "mushroom", "crop", "wheat", "seeds", "sprouts", "roots", "coral_fan", "pink_petals", "sweet_berry", "tripwire",
        "bamboo_sapling", "propagule", "pitcher_crop", "torchflower", "rose", "peony", "lilac", "sunflower", "cobweb", "web", "pane_glass_none"};
    for (const char* e : contains) if (s.find(e) != string::npos && s.find("block") == string::npos) return true;
    return false;
}


// ---------------------------------------------------------------------------------------------------------------
// Survival rules ("canSurvive"). Keyed on the block's bare name (no "minecraft:" prefix).
// ---------------------------------------------------------------------------------------------------------------
namespace {
string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool inSet(const string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++) if (s == list[i]) return true;
    return false;
}
#define IN_SET(s, arr) inSet((s), (arr), sizeof(arr) / sizeof((arr)[0]))

bool isLiquidName(const string& s) { return s == "water" || s == "flowing_water" || s == "lava" || s == "flowing_lava"; }
bool isAirName(const string& s) { return s == "air" || s == "cave_air" || s == "void_air"; }

// Blocks plants may stand on (vanilla "dirt" family + farmland).
bool dirtFamily(const string& s) {
    static const char* k[] = {"grass_block", "grass", "dirt", "coarse_dirt", "podzol", "mycelium", "rooted_dirt", "dirt_with_roots",
                              "moss_block", "pale_moss_block", "mud", "muddy_mangrove_roots", "farmland"};
    return IN_SET(s, k);
}
bool sandFamily(const string& s) { return s == "sand" || s == "red_sand"; }
bool terracottaName(const string& s) {
    if (s.find("glazed") != string::npos) return false;
    return s == "hardened_clay" || s.find("terracotta") != string::npos || s.find("stained_hardened_clay") != string::npos;
}

// A block another block can be attached to / stand on (full-ish, not a plant, liquid, leaves or partial block).
bool solidSupport(const string& rawName) {
    const string s = bare(rawName);
    if (isAirName(s) || isLiquidName(s) || blockIsReplaceable(s)) return false;
    static const char* partial[] = {"leaves", "slab", "stairs", "fence", "_wall", "pane", "iron_bars", "chain", "lantern", "door",
                                    "trapdoor", "sign", "_bed", "cake", "torch", "carpet", "rail", "button", "lever",
                                    "pressure_plate", "sapling", "flower", "tulip", "candle", "banner", "vine", "web", "scaffolding",
                                    "head", "skull", "pot", "anvil", "hopper", "cauldron", "lightning_rod", "end_rod", "campfire"};
    for (const char* e : partial) if (s.find(e) != string::npos) return false;
    if (blockIsPassable(s) && s.find("ore") == string::npos && s.find("lamp") == string::npos) return false;
    return true;
}

// Plants that only survive on dirt-family blocks.
bool isDirtPlant(const string& s) {
    static const char* k[] = {"short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "double_plant", "dandelion", "poppy",
        "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip", "white_tulip", "pink_tulip", "oxeye_daisy",
        "cornflower", "lily_of_the_valley", "wither_rose", "torchflower", "yellow_flower", "red_flower", "sunflower", "lilac",
        "rose_bush", "peony", "pink_petals", "wildflowers", "sweet_berry_bush", "bush", "firefly_bush", "pitcher_plant", "sapling"};
    return IN_SET(s, k) || endsWith(s, "_sapling");
}
bool isCrop(const string& s) {
    static const char* k[] = {"wheat", "carrots", "potatoes", "beetroot", "melon_stem", "pumpkin_stem", "torchflower_crop", "pitcher_crop",
        "wheat_seeds", "beetroot_seeds", "melon_seeds", "pumpkin_seeds", "torchflower_seeds", "pitcher_pod", "carrot", "potato"};
    return IN_SET(s, k);
}
bool isTorch(const string& s) { return s == "torch" || endsWith(s, "_torch"); }
}  // namespace

bool blockCanSurviveAt(const string& rawName, int32_t x, int32_t y, int32_t z, int face) {
    const string s = bare(rawName);
    const string below = bare(trueBlockAt(x, y - 1, z));

    // the block a wall/side-mounted thing is attached to (opposite the clicked face)
    static const int dx[6] = {0, 0, 0, 0, 1, -1}, dy[6] = {1, -1, 0, 0, 0, 0}, dz[6] = {0, 0, 1, -1, 0, 0};
    const int f = (face >= 0 && face <= 5) ? face : 1;
    const string support = trueBlockAt(x + dx[f], y + dy[f], z + dz[f]);

    if (endsWith(s, "_door"))             return solidSupport(below);
    if (isTorch(s))                       return f != 0 && solidSupport(support);
    if (s == "ladder")                    return f >= 2 && solidSupport(support);
    if (endsWith(s, "button") || s == "lever") return solidSupport(support);

    if (s == "bamboo" || s == "bamboo_sapling")
        return dirtFamily(below) || sandFamily(below) || below == "gravel" || below == "bamboo" || below == "bamboo_sapling";
    if (s == "azalea" || s == "flowering_azalea" || s == "mangrove_propagule")
        return dirtFamily(below) || below == "clay";
    if (isDirtPlant(s))                   return dirtFamily(below);

    if (s == "deadbush" || s == "dead_bush" || s == "short_dry_grass" || s == "tall_dry_grass")
        return sandFamily(below) || terracottaName(below) || dirtFamily(below);

    if (s == "cactus") {
        if (!(sandFamily(below) || below == "cactus")) return false;
        const int nx[4] = {1, -1, 0, 0}, nz[4] = {0, 0, 1, -1};
        for (int i = 0; i < 4; i++) {
            const string n = bare(trueBlockAt(x + nx[i], y, z + nz[i]));
            if (!(isAirName(n) || blockIsPassable(n))) return false;       // vanilla: no solid neighbours
        }
        return true;
    }
    if (s == "sugar_cane" || s == "reeds") {
        if (below == "sugar_cane" || below == "reeds") return true;
        if (!(dirtFamily(below) || sandFamily(below))) return false;
        const int nx[4] = {1, -1, 0, 0}, nz[4] = {0, 0, 1, -1};
        for (int i = 0; i < 4; i++) {
            const string n = bare(trueBlockAt(x + nx[i], y - 1, z + nz[i]));
            if (n == "water" || n == "flowing_water" || n == "frosted_ice") return true;
        }
        return false;
    }
    if (s == "brown_mushroom" || s == "red_mushroom") return solidSupport(below);
    if (isCrop(s))                        return below == "farmland";
    if (s == "nether_wart")               return below == "soul_sand";
    if (s.find("carpet") != string::npos) return !isAirName(below) && !isLiquidName(below);
    if (endsWith(s, "rail") || s.find("pressure_plate") != string::npos ||
        s == "redstone" || s == "redstone_wire" || s == "repeater" || s == "comparator" ||
        s == "unpowered_repeater" || s == "powered_repeater" || s == "unpowered_comparator" || s == "powered_comparator")
        return solidSupport(below);
    return true;
}


// ---------------------------------------------------------------------------------------------------------------
// Two-block-tall plants
// ---------------------------------------------------------------------------------------------------------------
bool isDoublePlant(const string& rawName) {
    static const char* k[] = {"tall_grass", "large_fern", "lilac", "peony", "rose_bush", "sunflower", "pitcher_plant"};
    const string s = bare(rawName);
    return IN_SET(s, k);
}

int doublePlantHalf(int32_t x, int32_t y, int32_t z) {
    const string n = trueBlockAt(x, y, z);
    if (!isDoublePlant(n)) return 0;
    if (trueBlockAt(x, y - 1, z) == n) return 2;
    if (trueBlockAt(x, y + 1, z) == n) return 1;
    return 0;
}

int32_t doublePlantHash(const string& rawName, bool upper) {
    const string n = rawName.rfind("minecraft:", 0) == 0 ? rawName : "minecraft:" + rawName;
    return computeBlockHash(n, {{"upper_block_bit", BlockStateValue::ofByte(upper ? 1 : 0)}});
}
