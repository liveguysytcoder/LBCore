#include "ImportedWorld.h"
#include "BlockEntities.h"
#include "BlockUpgrade.h"
#include "Dimension.h"
#include "MapReader.h"
#include "NbtTree.h"
#include <cstring>
#include <algorithm>
#include <array>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <tuple>
#include <utility>

using namespace std;

namespace {

inline int minSub() { return dimensionMinY() >> 4; }
inline int maxSub() { return dimensionMaxY() >> 4; }

struct State { BlockDesc desc; int32_t hash; };
deque<State> g_states;                        // [0] is air; a deque so references survive growth
map<tuple<int32_t, string, int>, uint16_t> g_stateIds;
set<string> g_logged;

struct Sub {
    vector<uint16_t> layer[2];                // 4096 state ids, index x<<8 | z<<4 | y; empty = none
    bool fixed = false;
};
struct Column {
    map<int, const string*> subs;
    const string* legacy = nullptr;
    const string* entities = nullptr;
    // Biome records, best first: Data3D (0x2B, 1.18+), Data2D (0x2D), Data2DLegacy (0x2E). The pre-1.0 terrain
    // record (`legacy`) carries biomes too.
    const string* biome3d = nullptr;
    const string* biome2d = nullptr;
    const string* biome2dLegacy = nullptr;
};

bool g_active = false;
map<string, string> g_records;
ImportedEntityRecords g_entityRecords;
map<pair<int32_t, int32_t>, Column> g_allColumns[kDimensionCount];
map<tuple<int32_t, int, int32_t>, Sub> g_allCaches[kDimensionCount];
map<pair<int32_t, int32_t>, Column>& columns() { return g_allColumns[currentDimension()]; }
map<tuple<int32_t, int, int32_t>, Sub>& cache() { return g_allCaches[currentDimension()]; }
int32_t g_spawn[3] = {0, 64, 0};
// What level.dat itself asks for (before any safety check); see importedLevelSpawn().
int32_t g_levelSpawn[3] = {0, 0, 0};
bool g_levelSpawnValid = false, g_levelSpawnHasY = false;

void logOnce(const string& what) {
    if (g_logged.size() < 200 && g_logged.insert(what).second) cout << "[Import] " << what << "\n";
}

uint16_t intern(BlockDesc b) {
    if (!b.known) {
        logOnce("unknown block " + b.name + " -> shown as minecraft:info_update");
        b = BlockDesc();
        b.name = "minecraft:info_update";
    } else if (!b.note.empty()) {
        logOnce(b.note);
    }
    const int32_t hash = blockDescHash(b);
    const int flags = (b.needsConnections ? 1 : 0) | (b.needsCorner ? 2 : 0) | (b.needsDoorHalf ? 4 : 0);
    auto key = make_tuple(hash, b.name, flags);
    auto it = g_stateIds.find(key);
    if (it != g_stateIds.end()) return it->second;
    if (g_states.size() >= 65535) return 0;
    g_states.push_back({std::move(b), hash});
    return g_stateIds[key] = uint16_t(g_states.size() - 1);
}

// ---------------------------------------------------------------- decoding
bool decodeStorage(const uint8_t* d, size_t n, size_t& o, vector<uint16_t>& out) {
    if (o >= n) return false;
    const int bits = d[o] >> 1;
    const bool runtime = d[o] & 1;
    o++;
    if (runtime || !(bits <= 6 || bits == 8 || bits == 16)) return false;
    const size_t words = o;
    const int per = bits ? 32 / bits : 0;
    if (bits) {
        const size_t bytes = size_t((4096 + per - 1) / per) * 4;
        if (bytes > n - o) return false;
        o += bytes;
    }
    uint32_t count = 1;
    // A uniform (0-bit) storage may or may not carry a count; a compound tag starts with 0x0A.
    if (bits || (o < n && d[o] != 0x0A)) {
        if (n - o < 4) return false;
        count = d[o] | d[o + 1] << 8 | d[o + 2] << 16 | uint32_t(d[o + 3]) << 24;
        o += 4;
    }
    if (count < 1 || count > 4096) return false;
    vector<uint16_t> palette;
    for (uint32_t i = 0; i < count; i++) {
        Tag t;
        if (!readNbt(d, n, o, t)) return false;
        palette.push_back(intern(upgradePaletteEntry(t)));
    }
    out.assign(4096, palette[0]);
    for (int i = 0; bits && i < 4096; i++) {
        const size_t w = words + size_t(i / per) * 4;
        const uint32_t word = d[w] | d[w + 1] << 8 | d[w + 2] << 16 | uint32_t(d[w + 3]) << 24;
        const uint32_t v = (word >> ((i % per) * bits)) & ((1u << bits) - 1);
        out[size_t(i)] = v < palette.size() ? palette[v] : 0;
    }
    return true;
}

void decodeFlat(const uint8_t* ids, const uint8_t* meta, size_t metaIndex, map<int, uint16_t>& cache, uint16_t& out, int i) {
    const int id = ids[i];
    const int m = (meta[metaIndex >> 1] >> ((metaIndex & 1) * 4)) & 15;
    auto it = cache.find(id << 4 | m);
    if (it == cache.end()) it = cache.emplace(id << 4 | m, intern(upgradeLegacyBlock(id, m))).first;
    out = it->second;
}

bool decodeSub(const string& raw, Sub& s) {
    const uint8_t* d = reinterpret_cast<const uint8_t*>(raw.data());
    const size_t n = raw.size();
    if (n < 2) return false;
    const int version = d[0];
    if (version == 0 || (version >= 2 && version <= 7)) {
        if (n < 1 + 4096 + 2048) return false;
        s.layer[0].assign(4096, 0);
        map<int, uint16_t> cache;
        for (int i = 0; i < 4096; i++) decodeFlat(d + 1, d + 4097, size_t(i), cache, s.layer[0][size_t(i)], i);
        return true;
    }
    if (version != 1 && version != 8 && version != 9) return false;
    size_t o = 1;
    int layers = 1;
    if (version != 1) layers = d[o++];
    if (version == 9) o++; // y index, already known from the key
    for (int l = 0; l < layers && l < 2; l++)
        if (!decodeStorage(d, n, o, s.layer[l])) return l > 0;
    return true;
}

// ---------------------------------------------------------------- generated Nether
// Plain terrain for Nether chunks the map does not have. It depends only on the coordinates, so it is
// the same after every restart; what players change in it is saved like any other block edit.
void ensureStates() {
    if (!g_states.empty()) return;
    BlockDesc air;
    air.name = "minecraft:air";
    intern(air);
}

uint16_t stateOf(const char* name) {
    Tag entry, n;
    entry.type = 10;
    n.type = 8;
    n.s = name;
    entry.fields["name"] = n;
    return intern(upgradePaletteEntry(entry));
}

double noiseAt(int32_t x, int32_t z, int cell, uint32_t salt) { // smooth value noise, 0..1
    auto corner = [&](int32_t a, int32_t b) {
        uint32_t h = uint32_t(a) * 374761393u + uint32_t(b) * 668265263u + salt * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return double((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
    };
    const int32_t gx = (x >= 0 ? x : x - cell + 1) / cell, gz = (z >= 0 ? z : z - cell + 1) / cell;
    double fx = double(x - gx * cell) / cell, fz = double(z - gz * cell) / cell;
    fx = fx * fx * (3 - 2 * fx);
    fz = fz * fz * (3 - 2 * fz);
    const double a = corner(gx, gz) + (corner(gx + 1, gz) - corner(gx, gz)) * fx;
    const double b = corner(gx, gz + 1) + (corner(gx + 1, gz + 1) - corner(gx, gz + 1)) * fx;
    return a + (b - a) * fz;
}

void generateNether(Sub& s, int32_t cx, int sy, int32_t cz) {
    ensureStates();
    const uint16_t rock = stateOf("minecraft:netherrack"), bedrock = stateOf("minecraft:bedrock"), lava = stateOf("minecraft:lava");
    s.layer[0].assign(4096, 0);
    for (int x = 0; x < 16; x++)
        for (int z = 0; z < 16; z++) {
            const int32_t wx = cx * 16 + x, wz = cz * 16 + z;
            const int floor = 24 + int(noiseAt(wx, wz, 24, 1) * 18);     // below 31 there is lava
            const int ceiling = 104 + int(noiseAt(wx, wz, 16, 2) * 16);
            for (int y = 0; y < 16; y++) {
                const int wy = sy * 16 + y;
                uint16_t id = 0;
                if (wy == 0 || wy == 127) id = bedrock;
                else if (wy <= floor || wy >= ceiling) id = rock;
                else if (wy <= 31) id = lava;
                s.layer[0][size_t(x << 8 | z << 4 | y)] = id;
            }
        }
    s.fixed = true;
}

// ---------------------------------------------------------------- generated End
// The main island is a disc of end stone, thickest in the middle, in empty space; the arrival platform
// stands where the game puts it. Like the Nether this depends only on the coordinates.
constexpr int kEndPlatformX = 100, kEndPlatformZ = 0, kEndPlatformY = 48;   // centre of the 5x5 obsidian platform

bool onEndPlatform(int32_t x, int32_t z) { return std::abs(x - kEndPlatformX) <= 2 && std::abs(z - kEndPlatformZ) <= 2; }

// Island column at x, z: false if there is none there.
bool endIslandColumn(int32_t x, int32_t z, int& bottom, int& top) {
    const double d = std::sqrt(double(x) * x + double(z) * z);
    if (d > 70) return false;
    const double radius = 52 + noiseAt(x, z, 20, 3) * 10;
    if (d >= radius) return false;
    const double t = 1.0 - d / radius;
    top = 55 + int(t * 9);
    bottom = top - (6 + int(t * 26)) + 1;
    return true;
}

// Highest generated block of a chunk, -1 if the chunk is empty space.
int endChunkTop(int32_t cx, int32_t cz) {
    int best = -1;
    for (int x = 0; x < 16; x++)
        for (int z = 0; z < 16; z++) {
            int bottom, top;
            if (endIslandColumn(cx * 16 + x, cz * 16 + z, bottom, top)) best = std::max(best, top);
            if (onEndPlatform(cx * 16 + x, cz * 16 + z)) best = std::max(best, kEndPlatformY);
        }
    return best;
}

bool generateEnd(Sub& s, int32_t cx, int sy, int32_t cz) {
    if (endChunkTop(cx, cz) < sy * 16) return false;       // nothing there: empty space
    ensureStates();
    const uint16_t stone = stateOf("minecraft:end_stone"), obsidian = stateOf("minecraft:obsidian");
    s.layer[0].assign(4096, 0);
    for (int x = 0; x < 16; x++)
        for (int z = 0; z < 16; z++) {
            const int32_t wx = cx * 16 + x, wz = cz * 16 + z;
            int bottom, top;
            const bool island = endIslandColumn(wx, wz, bottom, top);
            for (int y = 0; y < 16; y++) {
                const int wy = sy * 16 + y;
                uint16_t id = 0;
                if (island && wy >= bottom && wy <= top) id = stone;
                if (onEndPlatform(wx, wz) && wy == kEndPlatformY) id = obsidian;
                s.layer[0][size_t(x << 8 | z << 4 | y)] = id;
            }
        }
    s.fixed = true;
    return true;
}

bool hasMapChunk(int32_t cx, int32_t cz) {
    auto it = columns().find({cx, cz});
    return it != columns().end() && (!it->second.subs.empty() || it->second.legacy);
}

Sub* subAt(int32_t cx, int sy, int32_t cz) {
    auto key = make_tuple(cx, sy, cz);
    auto hit = cache().find(key);
    if (hit != cache().end()) return &hit->second;
    if (currentDimension() != kOverworld && !hasMapChunk(cx, cz)) {
        if (sy < minSub() || sy > maxSub()) return nullptr;
        if (cache().size() > 4096) cache().clear();   // generated sections are cheap to make again
        Sub s;
        if (currentDimension() == kNether) generateNether(s, cx, sy, cz);
        else if (!generateEnd(s, cx, sy, cz)) return nullptr;
        return &(cache()[key] = std::move(s));
    }
    auto col = columns().find({cx, cz});
    if (col == columns().end()) return nullptr;
    Sub s;
    auto raw = col->second.subs.find(sy);
    if (raw != col->second.subs.end()) {
        if (!decodeSub(*raw->second, s)) {
            logOnce("sub-chunk " + to_string(cx) + "," + to_string(sy) + "," + to_string(cz) + " is damaged or has unsupported version " +
                    to_string(raw->second->empty() ? -1 : int(uint8_t((*raw->second)[0]))) + "; left empty");
            s = Sub();
        }
    } else if (col->second.legacy && sy >= 0 && sy < 8 && col->second.legacy->size() >= 32768 + 16384) {
        const uint8_t* d = reinterpret_cast<const uint8_t*>(col->second.legacy->data());
        s.layer[0].assign(4096, 0);
        map<int, uint16_t> cache;
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++) {
                    const int i = x << 11 | z << 7 | (sy * 16 + y);
                    decodeFlat(d, d + 32768, size_t(i), cache, s.layer[0][size_t(x << 8 | z << 4 | y)], i);
                }
    } else {
        return nullptr;
    }
    return &(cache()[key] = std::move(s));
}

const State& rawState(int32_t x, int32_t y, int32_t z, int layer = 0) {
    ensureStates();
    const Sub* s = (y >= dimensionMinY() && y < dimensionMaxY() + 1) ? subAt(x >> 4, y >> 4, z >> 4) : nullptr;
    if (!s || s->layer[layer].empty()) return g_states[0];
    return g_states[s->layer[layer][size_t((x & 15) << 8 | (z & 15) << 4 | (y & 15))]];
}

// ---------------------------------------------------------------- states older versions did not store
bool has(const string& n, const char* part) { return n.find(part) != string::npos; }

bool ends(const string& n, const char* suf) {
    const string s = suf;
    return n.size() >= s.size() && n.compare(n.size() - s.size(), s.size(), s) == 0;
}

// Roughly "a full cube": what fences, panes, walls and wires treat as something to attach to.
bool solid(const string& n) {
    if (n == "minecraft:grass_block" || n == "minecraft:sea_lantern" || n == "minecraft:mushroom_stem" || has(n, "command_block"))
        return true;
    if (n == "minecraft:bamboo" || n == "minecraft:snow_layer" || n == "minecraft:bed") return false;
    for (const char* part : {":air", "_slab", "_stairs", "_wall", "_pane", "_door", "fence", "leaves", "water", "lava", "_sign", "torch",
                             "flower", "grass", "fern", "tulip", "daisy", "carpet", "button", "pressure_plate", "rail", "sapling",
                             "ladder", "vine", "lantern", "chain", "_bars", "candle", "_head", "_skull", "banner", "lever", "_coral",
                             "roots", "sprouts", "fungus", "dripstone", "cactus", "chest", "anvil", "campfire", "scaffolding",
                             "web", "redstone_wire", "repeater", "comparator", "wheat", "carrots", "potatoes", "beetroot",
                             "reeds", "_stem", "trapdoor", "_bush", "poppy", "dandelion", "orchid", "allium", "bluet"})
        if (has(n, part)) return false;
    return true;
}

bool isFence(const string& n) { return ends(n, "_fence"); }
bool isPane(const string& n) { return ends(n, "_pane") || ends(n, "_bars"); }
bool isWall(const string& n) { return ends(n, "_wall"); }

// A fence gate joins its two ends: east/west when it faces north or south.
bool gateJoins(const State& o, bool eastWest) {
    auto it = o.desc.states.find("minecraft:cardinal_direction");
    if (it == o.desc.states.end()) return true;
    return (it->second.s == "north" || it->second.s == "south") == eastWest;
}

bool connects(const string& self, const State& other, bool eastWest) {
    const string& n = other.desc.name;
    if (has(self, "trip_wire")) return n == self || has(n, "tripwire_hook");
    if (isPane(self)) return isPane(n) || isWall(n) || solid(n);
    if (has(n, "fence_gate")) return gateJoins(other, eastWest);
    if (isFence(self) && isFence(n)) return (self == "minecraft:nether_brick_fence") == (n == "minecraft:nether_brick_fence");
    if (isWall(self)) return isWall(n) || isPane(n) || solid(n);
    return solid(n);
}

const pair<const char*, pair<int, int>> kSides[] = {{"east", {1, 0}}, {"west", {-1, 0}}, {"south", {0, 1}}, {"north", {0, -1}}};

bool powers(const string& n) {
    for (const char* part : {"redstone_wire", "redstone_torch", "redstone_block", "lever", "button", "pressure_plate", "detector",
                             "repeater", "comparator", "trapped_chest", "tripwire_hook", "target", "observer"})
        if (has(n, part)) return true;
    return false;
}

void connectWire(BlockDesc& b, int32_t x, int32_t y, int32_t z) {
    const bool open = !solid(rawState(x, y + 1, z).desc.name);
    string shape[4];
    int count = 0, only = 0;
    for (int i = 0; i < 4; i++) {
        const int32_t nx = x + kSides[i].second.first, nz = z + kSides[i].second.second;
        const string& n = rawState(nx, y, nz).desc.name;
        shape[i] = "none";
        if (open && rawState(nx, y + 1, nz).desc.name == "minecraft:redstone_wire") shape[i] = "up";
        else if (powers(n) || (!solid(n) && rawState(nx, y - 1, nz).desc.name == "minecraft:redstone_wire")) shape[i] = "side";
        if (shape[i] != "none") { count++; only = i; }
    }
    if (count == 1) shape[only ^ 1] = "side"; // a single connection draws a straight line
    for (int i = 0; i < 4; i++) b.states[string("redstone_") + kSides[i].first].s = shape[i];
}

void connectWall(BlockDesc& b, int32_t x, int32_t y, int32_t z) {
    const string& above = rawState(x, y + 1, z).desc.name;
    const bool covered = solid(above) || isWall(above);
    bool on[4];
    for (int i = 0; i < 4; i++) {
        on[i] = connects(b.name, rawState(x + kSides[i].second.first, y, z + kSides[i].second.second), i < 2);
        b.states[string("wall_connection_type_") + kSides[i].first].s = on[i] ? (covered ? "tall" : "short") : "none";
    }
    const bool straight = on[0] == on[1] && on[2] == on[3] && on[0] != on[2];
    b.states["wall_post_bit"].i = !straight || isWall(above) || has(above, "torch");
}

void connect(BlockDesc& b, int32_t x, int32_t y, int32_t z) {
    if (b.name == "minecraft:redstone_wire") return connectWire(b, x, y, z);
    if (isWall(b.name)) return connectWall(b, x, y, z);
    for (int i = 0; i < 4; i++) {
        const string key = string("minecraft:connection_") + kSides[i].first;
        if (b.states.count(key))
            b.states[key].i = connects(b.name, rawState(x + kSides[i].second.first, y, z + kSides[i].second.second), i < 2);
    }
}

// weirdo_direction: 0 east, 1 west, 2 south, 3 north.
const int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1};
const int kLeftOf[4] = {3, 2, 0, 1}; // counter-clockwise neighbour direction

int stairDir(const State& s) {
    auto it = s.desc.states.find("weirdo_direction");
    return it == s.desc.states.end() || !has(s.desc.name, "_stairs") ? -1 : int(it->second.i) & 3;
}
int upside(const State& s) {
    auto it = s.desc.states.find("upside_down_bit");
    return it == s.desc.states.end() ? 0 : int(it->second.i);
}

string cornerShape(int32_t x, int32_t y, int32_t z, const State& s) {
    const int dir = stairDir(s);
    if (dir < 0) return "none";
    auto free = [&](int side) {
        const State& o = rawState(x + kDx[side], y, z + kDz[side]);
        return stairDir(o) != dir || upside(o) != upside(s);
    };
    for (int back = 0; back < 2; back++) { // the step ahead makes outer corners, the one behind inner ones
        const int look = back ? (dir ^ 1) : dir;
        const State& o = rawState(x + kDx[look], y, z + kDz[look]);
        const int od = stairDir(o);
        if (od < 0 || upside(o) != upside(s) || (od >> 1) == (dir >> 1)) continue;
        if (!free(back ? od : (od ^ 1))) continue;
        return string(back ? "inner_" : "outer_") + (od == kLeftOf[dir] ? "left" : "right");
    }
    return "none";
}

// Calls fn for each saved block entity of a column that has a position.
template <class F> void forEachEntity(int32_t cx, int32_t cz, F&& fn) {
    auto it = columns().find({cx, cz});
    if (it == columns().end() || !it->second.entities) return;
    const string& raw = *it->second.entities;
    size_t o = 0;
    while (o < raw.size()) {
        Tag t;
        if (!readNbt(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), o, t) || t.type != 10) {
            logOnce("damaged block entity data in chunk " + to_string(cx) + "," + to_string(cz));
            return;
        }
        const Tag *x = t.get("x"), *y = t.get("y"), *z = t.get("z");
        if (x && y && z) fn(t, int32_t(x->i), int32_t(y->i), int32_t(z->i));
    }
}

// Older versions had one head block; the kind of head is only in its block entity.
void fixHeads(Sub& s, int32_t cx, int sy, int32_t cz) {
    forEachEntity(cx, cz, [&](const Tag& t, int32_t x, int32_t y, int32_t z) {
        const Tag *id = t.get("id"), *type = t.get("SkullType");
        if (!id || id->s != "Skull" || !type || type->i == 0 || (y >> 4) != sy || (x >> 4) != cx || (z >> 4) != cz) return;
        const size_t i = size_t((x & 15) << 8 | (z & 15) << 4 | (y & 15));
        BlockDesc b = g_states[s.layer[0][i]].desc;
        if (b.name != "minecraft:skeleton_skull") return;
        const string name = skullBlockName(type->i);
        if (name.empty()) { logOnce("unknown SkullType " + to_string(type->i) + "; shown as a skeleton skull"); return; }
        b.name = name;
        s.layer[0][i] = intern(std::move(b));
    });
}

void fixSub(Sub& s, int32_t cx, int sy, int32_t cz) {
    if (s.fixed) return;
    s.fixed = true;
    if (s.layer[0].empty()) return;
    fixHeads(s, cx, sy, cz);
    for (int i = 0; i < 4096; i++) {
        const State& st = g_states[s.layer[0][size_t(i)]];
        if (!st.desc.needsConnections && !st.desc.needsCorner && !st.desc.needsDoorHalf) continue;
        const int32_t x = cx * 16 + (i >> 8), y = sy * 16 + (i & 15), z = cz * 16 + ((i >> 4) & 15);
        BlockDesc b = st.desc;
        const State self = st; // intern() below may move g_states
        if (b.needsConnections) connect(b, x, y, z);
        if (b.needsCorner) b.states["minecraft:corner"].s = cornerShape(x, y, z, self);
        if (b.needsDoorHalf) {
            const bool upper = b.states.count("upper_block_bit") && b.states["upper_block_bit"].i;
            const State& other = rawState(x, y + (upper ? -1 : 1), z);
            if (other.desc.name == b.name) {
                for (const char* key : {"minecraft:cardinal_direction", "open_bit", "door_hinge_bit"}) {
                    const bool fromOther = upper ? string(key) != "door_hinge_bit" : string(key) == "door_hinge_bit";
                    auto it = other.desc.states.find(key);
                    if (fromOther && it != other.desc.states.end()) b.states[key] = it->second;
                }
            }
        }
        b.needsConnections = b.needsCorner = b.needsDoorHalf = false;
        s.layer[0][size_t(i)] = intern(std::move(b));
    }
}

const State& fixedState(int32_t x, int32_t y, int32_t z) {
    if (y >= dimensionMinY() && y < dimensionMaxY() + 1)
        if (Sub* s = subAt(x >> 4, y >> 4, z >> 4)) fixSub(*s, x >> 4, y >> 4, z >> 4);
    return rawState(x, y, z);
}

// ---------------------------------------------------------------- biomes
constexpr int kBiomeSections = 24; // Overworld column, y -64..319
constexpr int kPlainsBiome = 1, kNetherWastesBiome = 8, kTheEndBiome = 9;
int biomeSections() { return (dimensionMaxY() - dimensionMinY() + 1) / 16; }
int defaultBiome() { return currentDimension() == kNether ? kNetherWastesBiome : currentDimension() == kEnd ? kTheEndBiome : kPlainsBiome; }
// One entry per 16-high section, each 4096 biome ids indexed x<<8 | z<<4 | y (the same order as blocks).
using BiomeGrid = array<vector<uint16_t>, kBiomeSections>;

// Biome ids a vanilla Bedrock client knows (legacy numeric ids). Anything else is logged and shown as plains
// instead of being sent to the client.
bool knownBiome(int64_t id) {
    static const set<int> known = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30,
        31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49,
        127, 129, 130, 131, 132, 133, 134, 140, 149, 151, 155, 156, 157, 158, 160, 161, 162, 163, 164, 165, 166, 167,
        178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193};
    return id >= 0 && id <= 255 && known.count(int(id));
}

uint16_t cleanBiome(int64_t id) {
    if (knownBiome(id)) return uint16_t(id);
    logOnce("unknown biome id " + to_string(id) + " in the map; shown as the default biome");
    return uint16_t(defaultBiome());
}

uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

// Data3D: 256 x int16 height map, then one persisted palette storage per section from y = -64 upwards.
// A storage is: header (bits << 1 | flag), the index words (none for 0 bits), the palette count as int32
// (none for 0 bits: there is exactly one entry), then int32 biome ids. Header 0xFF means "same as the previous".
bool decodeBiomes3d(const string& raw, BiomeGrid& g) {
    const uint8_t* d = reinterpret_cast<const uint8_t*>(raw.data());
    const size_t n = raw.size();
    if (n < 512) return false;
    size_t o = 512;
    int sec = 0;
    bool damaged = false;
    while (sec < kBiomeSections && o < n) {
        const int bits = d[o++] >> 1;
        if (bits == 0x7F) {
            if (!sec) { damaged = true; break; }
            g[size_t(sec)] = g[size_t(sec - 1)];
            sec++;
            continue;
        }
        if (!(bits <= 6 || bits == 8 || bits == 16)) { damaged = true; break; }
        const size_t per = bits ? size_t(32 / bits) : 0;
        const size_t words = o;
        if (bits) {
            const size_t bytes = ((4096 + per - 1) / per) * 4;
            if (bytes > n - o) { damaged = true; break; }
            o += bytes;
        }
        uint32_t count = 1;
        if (bits) {
            if (n - o < 4) { damaged = true; break; }
            count = le32(d + o);
            o += 4;
        }
        if (count < 1 || count > 4096 || (n - o) / 4 < count) { damaged = true; break; }
        vector<uint16_t> palette;
        for (uint32_t i = 0; i < count; i++, o += 4) palette.push_back(cleanBiome(int32_t(le32(d + o))));
        vector<uint16_t>& out = g[size_t(sec)];
        out.assign(4096, palette[0]);
        for (int i = 0; bits && i < 4096; i++) {
            const uint32_t v = (le32(d + words + size_t(i / int(per)) * 4) >> ((i % int(per)) * bits)) & ((1u << bits) - 1);
            if (v < palette.size()) out[size_t(i)] = palette[v];
        }
        sec++;
    }
    if (!sec) return false;
    if (damaged) logOnce("biome data of a chunk is damaged; the rest of that column repeats the last readable section");
    for (; sec < kBiomeSections; sec++) g[size_t(sec)] = g[size_t(sec - 1)];
    return true;
}

// Older formats: one biome per column, indexed z*16 + x, `stride` bytes apart (4 when each entry is
// id + RGB colour, which only the id of is used).
bool decodeBiomes2d(const string& raw, size_t offset, size_t stride, BiomeGrid& g) {
    if (raw.size() < offset + 256 * stride) return false;
    const uint8_t* d = reinterpret_cast<const uint8_t*>(raw.data());
    uint16_t col[256];
    for (int i = 0; i < 256; i++) col[i] = cleanBiome(d[offset + size_t(i) * stride]);
    g[0].assign(4096, uint16_t(defaultBiome()));
    for (int x = 0; x < 16; x++)
        for (int z = 0; z < 16; z++)
            for (int y = 0; y < 16; y++) g[0][size_t(x << 8 | z << 4 | y)] = col[z * 16 + x];
    for (int s = 1; s < kBiomeSections; s++) g[size_t(s)] = g[0];
    return true;
}

// Fills `g` from the best record the column has. False (and plains everywhere) if it has none that can be read.
bool biomesOf(int32_t cx, int32_t cz, BiomeGrid& g) {
    auto col = columns().find({cx, cz});
    if (col != columns().end()) {
        const Column& c = col->second;
        if (c.biome3d) {
            if (decodeBiomes3d(*c.biome3d, g)) return true;
            logOnce("a Data3D biome record is unreadable; falling back to older biome data or plains");
        }
        if (c.biome2d && decodeBiomes2d(*c.biome2d, 512, 1, g)) return true;
        if (c.biome2dLegacy && (decodeBiomes2d(*c.biome2dLegacy, 512, 4, g) || decodeBiomes2d(*c.biome2dLegacy, 512, 1, g))) return true;
        if (c.legacy && decodeBiomes2d(*c.legacy, 32768 + 3 * 16384 + 256, 4, g)) return true;
    }
    for (auto& s : g) s.assign(4096, uint16_t(defaultBiome()));
    if (col != columns().end()) logOnce("some chunks have no readable biome data; they are shown as plains");
    return false;
}

void putZigzag(vector<uint8_t>& buf, int32_t v) {
    uint32_t u = (uint32_t(v) << 1) ^ uint32_t(v >> 31);
    while (u >= 0x80) { buf.push_back(uint8_t(u) | 0x80); u >>= 7; }
    buf.push_back(uint8_t(u));
}

// ---------------------------------------------------------------- spawn
bool isAir(int32_t x, int32_t y, int32_t z) { return rawState(x, y, z).desc.name == "minecraft:air"; }

int highestBlock(int32_t x, int32_t z) {
    for (int sy = importedTopSubChunk(x >> 4, z >> 4); sy >= minSub(); sy--)
        for (int y = 15; y >= 0; y--)
            if (!isAir(x, sy * 16 + y, z)) return sy * 16 + y;
    return INT32_MIN;
}

// level.dat stores the spawn as ints; very old or hand-edited files may use another integer width.
// Anything else (float, string, a value that does not fit) is ignored and logged, never trusted.
bool spawnField(const Tag& root, const char* key, int32_t& out) {
    const Tag* t = root.get(key);
    if (!t) return false;
    if (t->type < 1 || t->type > 4 || t->i < INT32_MIN || t->i > INT32_MAX) {
        logOnce(string("level.dat ") + key + " has an unusable value (tag type " + to_string(int(t->type)) + "); ignoring it");
        return false;
    }
    out = int32_t(t->i);
    return true;
}

// The few whole-number level.dat values other systems look at (the day cycle gamerule, the world time). Only byte / short /
// int / long tags are kept; anything stored another way is ignored and the vanilla default applies. The two weather
// levels are floats and are kept as yes / no (isRaining, isThundering).
std::map<std::string, int64_t> g_levelInts;

void captureLevelInts(const Tag& root) {
    g_levelInts.clear();
    static const char* const kKeys[] = {"dodaylightcycle", "Time", "currentTick", "keepinventory", "pvp", "Difficulty", "mobgriefing",
                                      "doweathercycle", "rainTime", "lightningTime"};
    for (const char* k : kKeys) {
        const Tag* t = root.get(k);
        if (t && t->type >= 1 && t->type <= 4) g_levelInts[k] = t->i;
    }
    static const pair<const char*, const char*> kLevels[] = {{"rainLevel", "isRaining"}, {"lightningLevel", "isThundering"}};
    for (const auto& k : kLevels) {
        const Tag* t = root.get(k.first);
        if (!t || t->type != 5) continue;
        const uint32_t bits = uint32_t(t->i);
        float level;
        memcpy(&level, &bits, sizeof level);
        g_levelInts[k.second] = level > 0.2f;
    }
}

void chooseSpawn(const Bytes& levelDat) {
    int32_t sx = 0, sy = 32767, sz = 0;
    g_levelSpawnValid = g_levelSpawnHasY = false;
    g_levelInts.clear();
    size_t o = 8;
    Tag root;
    if (levelDat.size() > 8 && readNbt(levelDat.data(), levelDat.size(), o, root)) {
        captureLevelInts(root);
        const bool hx = spawnField(root, "SpawnX", sx), hy = spawnField(root, "SpawnY", sy), hz = spawnField(root, "SpawnZ", sz);
        if (hx && hz) {
            g_levelSpawn[0] = sx; g_levelSpawn[1] = hy ? sy : 0; g_levelSpawn[2] = sz;
            g_levelSpawnValid = true; g_levelSpawnHasY = hy;
        } else {
            logOnce("level.dat has no usable SpawnX/SpawnZ; the spawn will be chosen from the chunks");
        }
    } else {
        logOnce("level.dat is missing or unreadable; choosing a spawn from the chunks");
    }
    if (sy > dimensionMinY() && sy < 319 && !isAir(sx, sy - 1, sz) && isAir(sx, sy, sz) && isAir(sx, sy + 1, sz)) {
        g_spawn[0] = sx; g_spawn[1] = sy; g_spawn[2] = sz;
        return;
    }
    // Columns ordered by distance from the wanted spawn; take the first block found.
    vector<pair<int64_t, pair<int32_t, int32_t>>> order;
    for (const auto& c : columns()) {
        const int64_t dx = int64_t(c.first.first) * 16 + 8 - sx, dz = int64_t(c.first.second) * 16 + 8 - sz;
        order.push_back({dx * dx + dz * dz, c.first});
    }
    sort(order.begin(), order.end());
    auto use = [&](int32_t x, int32_t z) {
        const int y = highestBlock(x, z);
        if (y == INT32_MIN) return false;
        g_spawn[0] = x; g_spawn[1] = y + 1; g_spawn[2] = z;
        return true;
    };
    if (use(sx, sz)) return;
    for (const auto& c : order)
        for (int i = 0; i < 256; i++)
            if (use(c.second.first * 16 + (i & 15), c.second.second * 16 + (i >> 4))) return;
    g_spawn[0] = sx; g_spawn[1] = 64; g_spawn[2] = sz;
}

} // namespace

bool isVanillaWorldFolder(const string& path) {
    error_code ec;
    if (!filesystem::is_directory(path + "/db", ec)) return false;
    try {
        vector<string> warnings;
        return !readChunkRecords(readMapFiles(path), warnings).empty();
    } catch (const exception& e) {
        cout << "[Import] could not inspect " << path << ": " << e.what() << "\n";
        return false;
    }
}

void loadImportedWorld(const string& path) {
    Bytes levelDat;
    vector<string> warnings;
    {
        MapFiles files = readMapFiles(path);
        g_entityRecords = ImportedEntityRecords();
        readMapRecords(files, warnings, g_records, g_entityRecords.actors);
        levelDat = std::move(files.levelDat);
    }
    for (const auto& w : warnings) cout << "[Import] WARNING: " << w << "\n";

    g_states.clear(); g_stateIds.clear(); g_logged.clear();
    for (auto& m : g_allColumns) m.clear();
    for (auto& m : g_allCaches) m.clear();
    DimensionScope overworld(kOverworld);
    ensureStates();

    size_t otherDimensions = 0, extraData = 0, outOfRange = 0;
    struct BiomeRecord { int dim; pair<int32_t, int32_t> at; uint8_t tag; const string* value; };
    vector<BiomeRecord> biomeRecords;
    for (const auto& [key, value] : g_records) {
        const uint8_t* k = reinterpret_cast<const uint8_t*>(key.data());
        auto i32 = [&](int o) { return int32_t(k[o] | k[o + 1] << 8 | k[o + 2] << 16 | uint32_t(k[o + 3]) << 24); };
        // Overworld keys are x, z, tag[, y]; other dimensions put their number before the tag.
        const bool other = key.size() >= 13;
        const int dim = other ? i32(8) : kOverworld;
        if (other && (dim < 1 || dim >= kDimensionCount)) { otherDimensions++; continue; }
        const size_t t = other ? 12 : 8;
        const uint8_t tag = k[t];
        auto& cols = g_allColumns[dim];
        const pair<int32_t, int32_t> at{i32(0), i32(4)};
        if (tag == 0x34) extraData++;
        if (tag == 0x32) (dim == kNether ? g_entityRecords.netherLegacy : dim == kEnd ? g_entityRecords.endLegacy : g_entityRecords.legacy).push_back({at, value});
        if (tag == 0x2B || tag == 0x2D || tag == 0x2E) biomeRecords.push_back({dim, at, tag, &value});
        if (tag == 0x2F) {
            if (key.size() <= t + 1) continue;
            const int sy = int8_t(k[t + 1]);
            if (sy < (dimensionMinYOf(dim) >> 4) || sy > (dimensionMaxYOf(dim) >> 4)) { outOfRange++; continue; }
            cols[at].subs[sy] = &value;
        } else if (tag == 0x30) cols[at].legacy = &value;
        else if (tag == 0x31) cols[at].entities = &value;
    }
    if (columns().empty()) throw runtime_error("the map contains no Overworld chunks");
    // Biome records only describe chunks that have blocks; they never create a chunk on their own.
    for (const BiomeRecord& r : biomeRecords) {
        auto col = g_allColumns[r.dim].find(r.at);
        if (col == g_allColumns[r.dim].end()) continue;
        (r.tag == 0x2B ? col->second.biome3d : r.tag == 0x2D ? col->second.biome2d : col->second.biome2dLegacy) = r.value;
    }
    size_t from3d = 0, from2d = 0, fromLegacy = 0, noBiomes = 0;
    for (const auto& c : columns()) {
        const Column& col = c.second;
        if (col.biome3d) from3d++;
        else if (col.biome2d || col.biome2dLegacy) from2d++;
        else if (col.legacy) fromLegacy++;
        else noBiomes++;
    }
    cout << "[Import] biomes: " << from3d << " chunks with 3D biome records, " << from2d << " with 2D biome records, " << fromLegacy
         << " from old terrain data, " << noBiomes << " without (shown as plains)\n";
    for (int d = 1; d < kDimensionCount; d++)
        if (!g_allColumns[d].empty()) cout << "[Import] " << g_allColumns[d].size() << " " << dimensionName(d) << " chunks\n";
    if (otherDimensions) cout << "[Import] data of an unknown dimension is present but not loaded\n";
    if (extraData) cout << "[Import] WARNING: " << extraData << " chunks have pre-1.2 extra block data, which is ignored\n";
    if (outOfRange) cout << "[Import] WARNING: " << outOfRange << " sub-chunks outside y -64..319 skipped\n";
    g_active = true;
    chooseSpawn(levelDat);
    cout << "[Import] " << path << ": " << columns().size() << " chunks, spawn (" << g_spawn[0] << ", " << g_spawn[1] << ", "
         << g_spawn[2] << ")\n";
}

bool importedWorldActive() { return g_active; }

ImportedEntityRecords takeImportedEntityRecords() { return std::move(g_entityRecords); }

void importedBlockAt(int32_t x, int32_t y, int32_t z, string& name, int32_t& hash) {
    const State& s = fixedState(x, y, z);
    name = s.desc.name;
    hash = s.hash;
}

void importedRawBlockAt(int32_t x, int32_t y, int32_t z, string& name, int32_t& hash) {
    const State& s = rawState(x, y, z);
    name = s.desc.name;
    hash = s.hash;
}

bool importedColumnCached(int32_t cx, int32_t cz) {
    for (int sy = minSub(); sy <= maxSub(); sy++)
        if (cache().count(make_tuple(cx, sy, cz))) return true;
    return false;
}

void importedDropColumn(int32_t cx, int32_t cz) {
    for (int sy = minSub(); sy <= maxSub(); sy++) cache().erase(make_tuple(cx, sy, cz));
}

bool importedExtraLayerAt(int32_t x, int32_t y, int32_t z, string& name, int32_t& hash) {
    const State& s = rawState(x, y, z, 1);
    if (s.desc.name == "minecraft:air") return false;
    name = s.desc.name;
    hash = s.hash;
    return true;
}

int importedTopSubChunk(int32_t cx, int32_t cz) {
    if (currentDimension() == kNether && !hasMapChunk(cx, cz)) return maxSub();
    if (currentDimension() == kEnd && !hasMapChunk(cx, cz)) return std::max(0, endChunkTop(cx, cz)) >> 4;
    auto it = columns().find({cx, cz});
    if (it == columns().end()) return minSub() - 1;
    int top = minSub() - 1;
    if (!it->second.subs.empty()) top = it->second.subs.rbegin()->first;
    if (it->second.legacy) top = max(top, 7);
    return top;
}

void appendImportedSubChunk(vector<uint8_t>& buf, int32_t cx, int32_t cz, int sy, const BlockOverride& over,
                            const BlockOverride& over1) {
    Sub* s = (sy >= minSub() && sy <= maxSub()) ? subAt(cx, sy, cz) : nullptr;
    if (s) fixSub(*s, cx, sy, cz);
    array<vector<int32_t>, 2> blocks;
    const int32_t airHash = g_states[0].hash;
    for (int l = 0; l < 2; l++) {
        if (!s || s->layer[l].empty()) continue;
        blocks[l].reserve(4096);
        for (uint16_t id : s->layer[l]) blocks[l].push_back(g_states[id].hash);
    }
    if (over) {
        for (int i = 0; i < 4096; i++) {
            int32_t h;
            if (!over(cx * 16 + (i >> 8), sy * 16 + (i & 15), cz * 16 + ((i >> 4) & 15), h)) continue;
            if (blocks[0].empty()) blocks[0].assign(4096, airHash);
            blocks[0][size_t(i)] = h;
            if (!blocks[1].empty()) blocks[1][size_t(i)] = airHash;
        }
    }
    if (over1) {
        for (int i = 0; i < 4096; i++) {
            int32_t h;
            if (!over1(cx * 16 + (i >> 8), sy * 16 + (i & 15), cz * 16 + ((i >> 4) & 15), h)) continue;
            if (blocks[1].empty()) {
                if (h == airHash) continue;           // clearing a layer that does not exist
                blocks[1].assign(4096, airHash);
            }
            blocks[1][size_t(i)] = h;
        }
    }
    const int layers = !blocks[1].empty() ? 2 : (!blocks[0].empty() ? 1 : 0);
    buf.push_back(9);
    buf.push_back(uint8_t(layers));
    buf.push_back(uint8_t(int8_t(sy)));
    auto zigzag = [&](int32_t v) {
        uint32_t u = (uint32_t(v) << 1) ^ uint32_t(v >> 31);
        while (u >= 0x80) { buf.push_back(uint8_t(u) | 0x80); u >>= 7; }
        buf.push_back(uint8_t(u));
    };
    for (int l = 0; l < layers; l++) {
        if (blocks[l].empty()) blocks[l].assign(4096, airHash);
        vector<int32_t> palette;
        map<int32_t, uint32_t> index;
        vector<uint32_t> idx;
        idx.reserve(4096);
        for (int32_t h : blocks[l]) {
            auto r = index.emplace(h, uint32_t(palette.size()));
            if (r.second) palette.push_back(h);
            idx.push_back(r.first->second);
        }
        int bits = 1;
        while ((1u << bits) < palette.size()) bits++;
        if (bits == 7) bits = 8; else if (bits > 8) bits = 16;
        const int per = 32 / bits;
        buf.push_back(uint8_t(bits << 1 | 1));
        for (int w = 0; w < 4096; w += per) {
            uint32_t word = 0;
            for (int j = 0; j < per && w + j < 4096; j++) word |= idx[size_t(w + j)] << (j * bits);
            for (int b = 0; b < 4; b++) buf.push_back(uint8_t(word >> (8 * b)));
        }
        zigzag(int32_t(palette.size()));
        for (int32_t h : palette) zigzag(h);
    }
}

void appendImportedBiomes(vector<uint8_t>& buf, int32_t cx, int32_t cz) {
    BiomeGrid g;
    biomesOf(cx, cz, g);
    for (int s = 0; s < biomeSections(); s++) {
        const vector<uint16_t>& sec = g[size_t(s)];
        if (s > 0 && sec == g[size_t(s - 1)]) { buf.push_back(0xFF); continue; } // same as the previous section
        vector<uint16_t> palette;
        vector<uint32_t> idx;
        idx.reserve(4096);
        for (uint16_t id : sec) {
            size_t i = find(palette.begin(), palette.end(), id) - palette.begin();
            if (i == palette.size()) palette.push_back(id);
            idx.push_back(uint32_t(i));
        }
        if (palette.size() == 1) { // uniform: no index words and no palette count
            buf.push_back(0x01);
            putZigzag(buf, palette[0]);
            continue;
        }
        int bits = 1;
        while ((1u << bits) < palette.size()) bits++;
        if (bits == 7) bits = 8; else if (bits > 8) bits = 16;
        const int per = 32 / bits;
        buf.push_back(uint8_t(bits << 1 | 1));
        for (int w = 0; w < 4096; w += per) {
            uint32_t word = 0;
            for (int j = 0; j < per && w + j < 4096; j++) word |= idx[size_t(w + j)] << (j * bits);
            for (int b = 0; b < 4; b++) buf.push_back(uint8_t(word >> (8 * b)));
        }
        putZigzag(buf, int32_t(palette.size()));
        for (uint16_t id : palette) putZigzag(buf, id);
    }
}

int importedBiomeAt(int32_t x, int32_t y, int32_t z) {
    if (y < dimensionMinY() || y >= dimensionMaxY() + 1) return -1;
    if (currentDimension() == kOverworld && columns().find({x >> 4, z >> 4}) == columns().end()) return -1;
    BiomeGrid g;
    biomesOf(x >> 4, z >> 4, g);
    return g[size_t((y >> 4) - minSub())][size_t((x & 15) << 8 | (z & 15) << 4 | (y & 15))];
}

void appendImportedBlockEntities(vector<uint8_t>& buf, int32_t cx, int32_t cz,
                                 const function<bool(int32_t, int32_t, int32_t)>& skip, int onlySubChunk) {
    forEachEntity(cx, cz, [&](Tag& t, int32_t x, int32_t y, int32_t z) {
        if ((onlySubChunk != 1000 && (y >> 4) != onlySubChunk) || (skip && skip(x, y, z))) return;
        upgradeBlockEntityForClient(t);
        writeNetworkNbt(buf, t);
    });
}

bool importedBlockEntity(int32_t x, int32_t y, int32_t z, Tag& out) {
    bool found = false;
    forEachEntity(x >> 4, z >> 4, [&](const Tag& t, int32_t ex, int32_t ey, int32_t ez) {
        if (ex == x && ey == y && ez == z) { out = t; found = true; }
    });
    return found;
}

void importedSpawn(int32_t& x, int32_t& y, int32_t& z) { x = g_spawn[0]; y = g_spawn[1]; z = g_spawn[2]; }

bool importedLevelInt(const std::string& key, int64_t& out) {
    const auto it = g_levelInts.find(key);
    if (it == g_levelInts.end()) return false;
    out = it->second;
    return true;
}

bool importedLevelSpawn(int32_t& x, int32_t& y, int32_t& z, bool& hasY) {
    x = g_levelSpawn[0]; y = g_levelSpawn[1]; z = g_levelSpawn[2];
    hasY = g_levelSpawnHasY;
    return g_levelSpawnValid;
}

void importedNearestChunks(int32_t x, int32_t z, size_t limit, vector<pair<int32_t, int32_t>>& out) {
    out.clear();
    vector<pair<int64_t, pair<int32_t, int32_t>>> order;
    order.reserve(columns().size());
    for (const auto& c : columns()) {
        const int64_t dx = int64_t(c.first.first) * 16 + 8 - x, dz = int64_t(c.first.second) * 16 + 8 - z;
        order.push_back({dx * dx + dz * dz, c.first});
    }
    sort(order.begin(), order.end());
    for (size_t i = 0; i < order.size() && i < limit; i++) out.push_back(order[i].second);
}
