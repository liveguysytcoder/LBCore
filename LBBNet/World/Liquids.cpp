#include "Liquids.h"
#include "WorldEdits.h"
#include "ImportedWorld.h"
#include "WorldState.h"
#include "ItemEntities.h"
#include "../Server/FileUtil.h"
#include "../Packets/BlockHash.h"
#include "../Packets/BlockDrops.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../../LBNet/Server/Clients.h"
#include "Config.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace std;

namespace liquid {
namespace {

constexpr int32_t kMinY = -64;   // origin of the packed cell keys; the build limits are dimensionMinY()/MaxY()
constexpr int kWaterDelay = 5, kLavaDelay = 30;          // game ticks between flow steps (overworld)
constexpr size_t kMaxDirty = 400000, kMaxParked = 40000, kMaxSavedCells = 100000;

bool enabled() { return getConfig().liquidFlow; }
int perTickBudget() { return max(1, min(getConfig().liquidUpdatesPerTick, 2000)); }

// ------------------------------------------------------------------ cell keys
inline uint64_t pack(int32_t x, int32_t y, int32_t z) {
    return (uint64_t(uint32_t(x) & 0x3FFFFFF) << 38) | (uint64_t(uint32_t(z) & 0x3FFFFFF) << 12) | uint64_t(uint32_t(y - kMinY) & 0xFFF);
}
inline void unpack(uint64_t k, int32_t& x, int32_t& y, int32_t& z) {
    x = int32_t(uint32_t((k >> 38) & 0x3FFFFFF) << 6) >> 6;
    z = int32_t(uint32_t((k >> 12) & 0x3FFFFFF) << 6) >> 6;
    y = int32_t(k & 0xFFF) + kMinY;
}
inline uint64_t chunkKey(int32_t cx, int32_t cz) { return (uint64_t(uint32_t(cx)) << 32) | uint32_t(cz); }

const int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};   // north, east, south, west

// ------------------------------------------------------------------ state
string g_dir;
struct PerDimension {
    bool savedNonEmpty = false;
    deque<uint64_t> dirtyQ{};
    unordered_set<uint64_t> dirtySet{};
    map<uint64_t, deque<uint64_t>> sched{};
    unordered_set<uint64_t> inSched{};
    unordered_map<uint64_t, unordered_set<uint64_t>> parked{};
    size_t parkedCount = 0;
    vector<uint64_t> orphans{};
    unordered_map<uint64_t, int32_t> l1{};
    unordered_set<uint64_t> l1Chunks{};
    string l1Path{};
    unordered_map<uint64_t, bool> loadedCache{};
};
PerDimension g_perDimension[kDimensionCount];
PerDimension& here() { return g_perDimension[currentDimension()]; }
uint64_t g_tick = 0;
chrono::steady_clock::time_point g_last = chrono::steady_clock::now(), g_lastWake = g_last, g_lastSave = g_last;
int g_sim = 0;          // >0 while the simulation itself edits blocks (its edits must not trigger waterlogging logic)
int g_inTick = 0;
int g_fizz = 0;
size_t g_maxWork = 0;



set<string> g_logged;

void logOnce(const string& what) {
    if (g_logged.size() >= 200 || !g_logged.insert(what).second) return;
    cout << "[Liquid] " << what << "\n";
}

// ------------------------------------------------------------------ block names
string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool endsWith(const string& s, const char* suf) {
    const string t = suf;
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}

enum : uint8_t { kWashable = 1, kWaterloggable = 2 };

uint8_t classifyUncached(const string& full) {
    const string s = bare(full);
    static const char* const washExact[] = {
        "short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "double_plant", "deadbush", "dead_bush",
        "short_dry_grass", "tall_dry_grass", "bush", "firefly_bush", "snow_layer", "fire", "soul_fire", "vine",
        "weeping_vines", "twisting_vines", "cave_vines", "glow_lichen", "sculk_vein", "hanging_roots", "web", "cobweb",
        "tripwire", "trip_wire", "string", "redstone_wire", "sweet_berry_bush", "pink_petals", "wildflowers",
        "leaf_litter", "brown_mushroom", "red_mushroom", "crimson_fungus", "warped_fungus", "crimson_roots",
        "warped_roots", "nether_sprouts", "nether_wart", "lever", "wheat", "carrots", "potatoes", "beetroot",
        "melon_stem", "pumpkin_stem", "torchflower_crop", "pitcher_crop", "bamboo_sapling", "dandelion", "poppy",
        "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose",
        "torchflower", "yellow_flower", "red_flower", "rose_bush", "peony", "lilac", "sunflower", "pitcher_plant",
        "spore_blossom", "torch", "rail", "golden_rail", "detector_rail", "activator_rail", "tripwire_hook",
    };
    for (const char* e : washExact) if (s == e) return kWashable;
    if (endsWith(s, "_sapling") || endsWith(s, "_tulip") || endsWith(s, "_torch") || endsWith(s, "_button") ||
        endsWith(s, "_pressure_plate"))
        return kWashable;
    // Blocks that can hold water inside themselves. Deliberately a short, certain list.
    if (s.find("double_") != string::npos) return 0;
    if (endsWith(s, "_slab") || endsWith(s, "_stairs") || endsWith(s, "_trapdoor") || endsWith(s, "_wall") ||
        endsWith(s, "_fence") || s == "nether_brick_fence" || endsWith(s, "glass_pane") || s == "iron_bars" ||
        endsWith(s, "_bars") || s == "chain" || endsWith(s, "_chain") || endsWith(s, "lantern") || s == "ladder" ||
        s.find("sign") != string::npos || s == "lightning_rod")
        return kWaterloggable;
    return 0;
}
uint8_t classify(const string& name) {
    static unordered_map<string, uint8_t> cache;
    auto it = cache.find(name);
    if (it != cache.end()) return it->second;
    return cache.emplace(name, classifyUncached(name)).first->second;
}

bool isAirName(const string& n) { return n == "minecraft:air" || n == "minecraft:cave_air" || n == "minecraft:void_air"; }

Kind liquidKind(const string& n) {
    if (n == "minecraft:water" || n == "minecraft:flowing_water") return Kind::Water;
    if (n == "minecraft:lava" || n == "minecraft:flowing_lava") return Kind::Lava;
    return Kind::None;
}

// ------------------------------------------------------------------ liquid <-> block state
int depthOf(const Fluid& f) { return f.falling ? 8 : (f.source() ? 0 : 8 - f.amount); }
Fluid fromDepth(Kind k, int depth) {
    Fluid f;
    f.kind = k;
    if (depth & 8) { f.amount = 8; f.falling = true; }
    else f.amount = uint8_t(8 - (depth & 7));
    return f;
}
const char* blockNameOf(const Fluid& f) {
    if (f.kind == Kind::Water) return f.source() ? "minecraft:water" : "minecraft:flowing_water";
    return f.source() ? "minecraft:lava" : "minecraft:flowing_lava";
}
int32_t hashOf(const Fluid& f) {
    static int32_t cache[3][16];
    static bool have[3][16];
    const int k = int(f.kind), d = depthOf(f);
    if (!have[k][d]) {
        cache[k][d] = computeBlockHash(blockNameOf(f), {{"liquid_depth", BlockStateValue::ofInt(d)}});
        have[k][d] = true;
    }
    return cache[k][d];
}
// block hash -> (kind, depth) for every liquid block this server can read or write
const unordered_map<int32_t, pair<Kind, int>>& hashTable() {
    static unordered_map<int32_t, pair<Kind, int>> t = [] {
        unordered_map<int32_t, pair<Kind, int>> m;
        const char* names[] = {"minecraft:water", "minecraft:flowing_water", "minecraft:lava", "minecraft:flowing_lava"};
        for (const char* n : names) for (int d = 0; d < 16; d++)
            m[computeBlockHash(n, {{"liquid_depth", BlockStateValue::ofInt(d)}})] = {liquidKind(n), d};
        return m;
    }();
    return t;
}
int32_t airHash() { static const int32_t h = defaultBlockHash("minecraft:air"); return h; }

// ------------------------------------------------------------------ second layer (water inside blocks)
bool layer1Water(int32_t x, int32_t y, int32_t z) {
    auto it = here().l1.find(pack(x, y, z));
    if (it != here().l1.end()) return it->second != airHash();
    string n;
    if (blockEditAt(x, y, z, n)) return false;           // an edit of the block clears the map's second layer
    if (importedWorldActive()) {
        string nm; int32_t h;
        if (importedExtraLayerAt(x, y, z, nm, h) && liquidKind(nm) == Kind::Water) return true;
    }
    return false;
}

void markDirty(int32_t x, int32_t y, int32_t z);
void flushUpdates() { if (g_inTick == 0) flushQueuedUpdateBlocks(); }

void appendL1Log(int32_t x, int32_t y, int32_t z, int32_t hash) {
    if (here().l1Path.empty()) return;
    FILE* f = fopen(here().l1Path.c_str(), "ab");
    if (!f) return;
    int32_t rec[4] = {x, y, z, hash};
    fwrite(rec, sizeof(rec), 1, f);
    fclose(f);
}

void setLayer1(int32_t x, int32_t y, int32_t z, int32_t hash) {
    here().l1[pack(x, y, z)] = hash;
    here().l1Chunks.insert(chunkKey(x >> 4, z >> 4));
    appendL1Log(x, y, z, hash);
    queueUpdateBlockForViewers(x, y, z, hash, 1);
    markDirty(x, y, z);
    flushUpdates();
}

// ------------------------------------------------------------------ reading cells
}  // namespace

Cell cellAt(int32_t x, int32_t y, int32_t z) {
    Cell c;
    if (y < dimensionMinY() || y > dimensionMaxY()) return c;
    c.name = trueBlockAt(x, y, z);
    const Kind k = liquidKind(c.name);
    if (k != Kind::None) {
        const auto& t = hashTable();
        auto it = t.find(trueBlockHashAt(x, y, z));
        if (it == t.end()) { logOnce("liquid block with an unknown state at (" + to_string(x) + ", " + to_string(y) + ", " + to_string(z) + ") left alone"); return c; }
        c.fluid = fromDepth(it->second.first, it->second.second);
        c.hold = true;
        return c;
    }
    if (isAirName(c.name)) { c.hold = true; return c; }
    if (classify(c.name) & kWashable) { c.hold = c.washable = true; return c; }
    if (layer1Water(x, y, z)) {
        c.fluid = fromDepth(Kind::Water, 0);
        c.inLayer1 = true;
    }
    return c;
}

namespace {

// ------------------------------------------------------------------ loaded areas
bool loaded(int32_t x, int32_t z) {
    const int32_t cx = x >> 4, cz = z >> 4;
    const uint64_t key = chunkKey(cx, cz);
    auto it = here().loadedCache.find(key);
    if (it != here().loadedCache.end()) return it->second;
    bool any = false;
    forEachViewer([&](ClientState& c) { if (c.spawned && c.sentChunks.count({cx, cz})) any = true; });
    here().loadedCache[key] = any;
    return any;
}

void park(uint64_t cell) {
    int32_t x, y, z;
    unpack(cell, x, y, z);
    if (here().parkedCount >= kMaxParked) { logOnce("too many liquid updates waiting for unloaded chunks; dropping new ones"); return; }
    if (here().parked[chunkKey(x >> 4, z >> 4)].insert(cell).second) here().parkedCount++;
}

void markCell(uint64_t k) {
    if (here().dirtyQ.size() >= kMaxDirty) { logOnce("liquid neighbour queue is full; some updates are dropped"); return; }
    if (here().dirtySet.insert(k).second) here().dirtyQ.push_back(k);
}
void markDirty(int32_t x, int32_t y, int32_t z) {
    static const int dy[7] = {0, 1, -1, 0, 0, 0, 0}, dx[7] = {0, 0, 0, 1, -1, 0, 0}, dz[7] = {0, 0, 0, 0, 0, 1, -1};
    for (int i = 0; i < 7; i++) {
        const int32_t ny = y + dy[i];
        if (ny >= dimensionMinY() && ny <= dimensionMaxY()) markCell(pack(x + dx[i], ny, z + dz[i]));
    }
}

void scheduleFlow(uint64_t cell, int delay) {
    if (!here().inSched.insert(cell).second) return;
    here().sched[g_tick + uint64_t(delay)].push_back(cell);
}

// ------------------------------------------------------------------ writing blocks
void editCell(int32_t x, int32_t y, int32_t z, const string& name, int32_t hash) {
    if (trueBlockHashAt(x, y, z) == hash) return;
    ++g_sim;
    recordBlockEdit(x, y, z, name, hash);
    --g_sim;
    queueUpdateBlockForViewers(x, y, z, hash, 0);
}
void setFluid(int32_t x, int32_t y, int32_t z, const Fluid& f) { editCell(x, y, z, blockNameOf(f), hashOf(f)); }
void setAir(int32_t x, int32_t y, int32_t z) { editCell(x, y, z, "minecraft:air", airHash()); }

void fizz(int32_t x, int32_t y, int32_t z) {
    if (g_fizz++ < 4) playSoundAt("random.fizz", x + 0.5f, y + 0.5f, z + 0.5f, 0.5f, 2.6f);
}

void washAway(Kind kind, int32_t x, int32_t y, int32_t z, const string& name) {
    if (kind != Kind::Water) return;                       // lava burns what it destroys
    vector<BlockDrop> drops;
    blockDrops(name, trueBlockHashAt(x, y, z), drops);
    for (const BlockDrop& d : drops) {
        ResolvedItem item;
        if (!resolveItemName(d.item, 0, item)) continue;
        ClientState::ItemStackSlot stack;
        stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
        stack.nbt = item.nbt; stack.count = uint16_t(d.count);
        spawnBlockDrop(stack, x, y, z);
    }
}

// ------------------------------------------------------------------ flow rules (FlowingFluid)
bool nether() { return currentDimension() == kNether; }
int dropOff(Kind k) { return k == Kind::Lava && !nether() ? 2 : 1; }   // Overworld lava loses 2 levels per block
int slopeMax(Kind k) { return k == Kind::Lava && !nether() ? 2 : 4; }
int delayOf(Kind k) { return k == Kind::Lava ? (nether() ? 10 : kLavaDelay) : kWaterDelay; }

Fluid fallingOf(Kind k) { Fluid f; f.kind = k; f.amount = 8; f.falling = true; return f; }

// The level a cell would have, pulled from its neighbours.
Fluid newLiquid(Kind kind, int32_t x, int32_t y, int32_t z) {
    int maxSide = 0, sources = 0;
    for (int i = 0; i < 4; i++) {
        const Cell n = cellAt(x + kDx[i], y, z + kDz[i]);
        if (n.fluid.kind != kind) continue;
        if (n.fluid.source()) sources++;
        maxSide = max(maxSide, int(n.fluid.amount));
    }
    if (kind == Kind::Water && sources >= 2) {               // infinite water: two sources and a floor
        const Cell below = cellAt(x, y - 1, z);
        if (!below.hold || (below.fluid.kind == kind && below.fluid.source())) return fromDepth(kind, 0);
    }
    if (cellAt(x, y + 1, z).fluid.kind == kind) return fallingOf(kind);
    const int k = maxSide - dropOff(kind);
    Fluid f;
    if (k > 0) { f.kind = kind; f.amount = uint8_t(k); }
    return f;
}

bool canSpreadTo(Kind kind, const Cell& to, bool down) {
    if (!to.hold) return false;
    if (to.fluid.kind == Kind::None) return true;
    if (to.fluid.kind == kind) return false;                 // same liquid updates itself
    if (kind == Kind::Water) return to.fluid.amount >= 4;    // water replaces lava at least 4/9 high
    return down;                                             // lava only flows down onto water (-> stone)
}

bool passThrough(Kind kind, const Cell& n) { return n.hold && !(n.fluid.kind == kind && n.fluid.source()); }

bool isHole(Kind kind, int32_t x, int32_t y, int32_t z) {
    const Cell b = cellAt(x, y - 1, z);
    return b.fluid.kind == kind || b.hold;
}

int slopeDistance(Kind kind, int32_t x, int32_t y, int32_t z, int distance, int from) {
    int best = 1000;
    for (int d = 0; d < 4; d++) {
        if (d == from) continue;
        const int32_t nx = x + kDx[d], nz = z + kDz[d];
        const Cell n = cellAt(nx, y, nz);
        if (!passThrough(kind, n)) continue;
        if (isHole(kind, nx, y, nz)) return distance;
        if (distance < slopeMax(kind)) best = min(best, slopeDistance(kind, nx, y, nz, distance + 1, (d + 2) & 3));
    }
    return best;
}

void spreadTo(Kind kind, int32_t x, int32_t y, int32_t z, bool down, const Cell& target, const Fluid& nf) {
    if (kind == Kind::Lava && down && target.fluid.kind == Kind::Water) {   // lava onto water: stone
        editCell(x, y, z, "minecraft:stone", defaultBlockHash("minecraft:stone"));
        fizz(x, y, z);
        return;
    }
    if (target.washable) washAway(kind, x, y, z, target.name);
    setFluid(x, y, z, nf);
}

void spreadToSides(uint64_t self, Kind kind, int32_t x, int32_t y, int32_t z, const Fluid& f) {
    int i = int(f.amount) - dropOff(kind);
    if (f.falling) i = 7;
    if (i <= 0) return;
    int best = 1000;
    struct Pick { int dir; Fluid nf; };
    vector<Pick> picks;
    for (int d = 0; d < 4; d++) {
        const int32_t nx = x + kDx[d], nz = z + kDz[d];
        const Cell n = cellAt(nx, y, nz);
        if (!passThrough(kind, n)) continue;
        const Fluid nf = newLiquid(kind, nx, y, nz);
        const int j = isHole(kind, nx, y, nz) ? 0 : slopeDistance(kind, nx, y, nz, 1, (d + 2) & 3);
        if (j < best) picks.clear();
        if (j <= best) { picks.push_back({d, nf}); best = j; }
    }
    for (const Pick& p : picks) {
        const int32_t nx = x + kDx[p.dir], nz = z + kDz[p.dir];
        const Cell t = cellAt(nx, y, nz);
        if (!canSpreadTo(kind, t, false) || p.nf.kind == Kind::None) continue;
        if (!loaded(nx, nz)) { park(self); continue; }
        spreadTo(kind, nx, y, nz, false, t, p.nf);
    }
}

void spread(uint64_t self, int32_t x, int32_t y, int32_t z, const Fluid& f) {
    if (f.kind == Kind::None) return;
    const Kind kind = f.kind;
    const Cell below = cellAt(x, y - 1, z);
    const Fluid nb = newLiquid(kind, x, y - 1, z);
    if (canSpreadTo(kind, below, true) && nb.kind != Kind::None) {
        if (!loaded(x, z)) { park(self); return; }
        spreadTo(kind, x, y - 1, z, true, below, nb);
        int sources = 0;
        for (int i = 0; i < 4; i++) { const Cell n = cellAt(x + kDx[i], y, z + kDz[i]); if (n.fluid.kind == kind && n.fluid.source()) sources++; }
        if (sources >= 3) spreadToSides(self, kind, x, y, z, f);
    } else if (f.source() || !isHole(kind, x, y, z)) {
        spreadToSides(self, kind, x, y, z, f);
    }
}

bool lavaTouchesWater(int32_t x, int32_t y, int32_t z) {   // water above or beside lava (not below it)
    if (cellAt(x, y + 1, z).fluid.kind == Kind::Water) return true;
    for (int i = 0; i < 4; i++) if (cellAt(x + kDx[i], y, z + kDz[i]).fluid.kind == Kind::Water) return true;
    return false;
}

void reactLava(int32_t x, int32_t y, int32_t z, const Fluid& f) {
    const char* b = f.source() ? "minecraft:obsidian" : "minecraft:cobblestone";
    editCell(x, y, z, b, defaultBlockHash(b));
    fizz(x, y, z);
}

void neighborUpdate(uint64_t cell) {
    int32_t x, y, z;
    unpack(cell, x, y, z);
    const Cell c = cellAt(x, y, z);
    if (c.fluid.kind == Kind::None) return;
    if (!loaded(x, z)) { park(cell); return; }
    if (c.fluid.kind == Kind::Lava && !c.inLayer1 && lavaTouchesWater(x, y, z)) { reactLava(x, y, z, c.fluid); return; }
    scheduleFlow(cell, delayOf(c.fluid.kind));
}

void flowTick(uint64_t cell) {
    int32_t x, y, z;
    unpack(cell, x, y, z);
    const Cell c = cellAt(x, y, z);
    if (c.fluid.kind == Kind::None) return;
    if (!loaded(x, z)) { park(cell); return; }
    const Kind kind = c.fluid.kind;
    Fluid f = c.fluid;
    if (kind == Kind::Lava && !c.inLayer1 && lavaTouchesWater(x, y, z)) { reactLava(x, y, z, f); return; }
    if (!c.inLayer1 && !f.source()) {
        const Fluid nf = newLiquid(kind, x, y, z);
        if (nf.kind == Kind::None) { setAir(x, y, z); f = Fluid(); }           // dries up
        else if (!(nf == f)) { setFluid(x, y, z, nf); f = nf; scheduleFlow(cell, delayOf(kind)); }
    }
    if (f.kind != Kind::None && !c.inLayer1) spread(cell, x, y, z, f);   // water inside a block stays put (it does not leak)
}

void resolveOrphans() {
    vector<uint64_t> list;
    list.swap(here().orphans);
    for (uint64_t k : list) {
        int32_t x, y, z;
        unpack(k, x, y, z);
        const string name = trueBlockAt(x, y, z);
        const Cell c = [&] { Cell t; t.name = name; t.hold = isAirName(name) || (classify(name) & kWashable); t.washable = !isAirName(name) && t.hold; return t; }();
        setLayer1(x, y, z, airHash());                                          // the second layer is empty from now on
        if (c.hold) {                                                            // block gone: the water is a block of its own
            if (c.washable) washAway(Kind::Water, x, y, z, name);
            setFluid(x, y, z, fromDepth(Kind::Water, 0));
        } else if (classify(name) & kWaterloggable) {
            setLayer1(x, y, z, hashOf(fromDepth(Kind::Water, 0)));
        }
    }
}

void runDimension() {
    here().loadedCache.clear();
    g_fizz = 0;
    ++g_inTick;
    beginEditBatch();
    resolveOrphans();
    int dirtyBudget = max(256, perTickBudget() * 8);
    while (!here().dirtyQ.empty() && dirtyBudget-- > 0) {
        const uint64_t c = here().dirtyQ.front();
        here().dirtyQ.pop_front();
        here().dirtySet.erase(c);
        neighborUpdate(c);
    }
    int budget = perTickBudget();
    while (budget > 0 && !here().sched.empty() && here().sched.begin()->first <= g_tick) {
        auto it = here().sched.begin();
        const uint64_t c = it->second.front();
        it->second.pop_front();
        if (it->second.empty()) here().sched.erase(it);
        here().inSched.erase(c);
        budget--;
        flowTick(c);
    }
    g_maxWork = max(g_maxWork, size_t(perTickBudget() - budget));
    endEditBatch();
    --g_inTick;
    flushQueuedUpdateBlocks();
}

void runTick() {
    g_tick++;
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        runDimension();
    }
}

void wakeParked() {
    here().loadedCache.clear();
    for (auto it = here().parked.begin(); it != here().parked.end();) {
        const int32_t cx = int32_t(uint32_t(it->first >> 32)), cz = int32_t(uint32_t(it->first));
        bool any = false;
        forEachViewer([&](ClientState& c) { if (c.spawned && c.sentChunks.count({cx, cz})) any = true; });
        if (!any) { ++it; continue; }
        for (uint64_t cell : it->second) markCell(cell);
        here().parkedCount -= it->second.size();
        it = here().parked.erase(it);
    }
}

void collectPending(vector<uint64_t>& out) {
    for (const auto& b : here().sched) for (uint64_t c : b.second) out.push_back(c);
    for (uint64_t c : here().dirtyQ) out.push_back(c);
    for (const auto& p : here().parked) for (uint64_t c : p.second) out.push_back(c);
}

}  // namespace

// ================================================================== public API
size_t pendingUpdates() {
    size_t n = 0;
    for (const PerDimension& d : g_perDimension) n += d.inSched.size() + d.dirtyQ.size() + d.parkedCount;
    return n;
}
bool busy() {
    if (!enabled()) return false;
    for (const PerDimension& d : g_perDimension)
        if (!d.dirtyQ.empty() || !d.sched.empty() || !d.orphans.empty()) return true;
    return false;
}

size_t maxFlowUpdatesPerTick() { return g_maxWork; }
void resetStats() { g_maxWork = 0; }

static void clearDimension() {
    here().dirtyQ.clear(); here().dirtySet.clear(); here().sched.clear(); here().inSched.clear();
    here().parked.clear(); here().parkedCount = 0; here().orphans.clear();
}

void clearPending() {
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        clearDimension();
    }
}

void noteBlockEdit(int32_t x, int32_t y, int32_t z) {
    if (!enabled() || y < dimensionMinY() || y > dimensionMaxY()) return;
    markDirty(x, y, z);
}

void beforeBlockEdit(int32_t x, int32_t y, int32_t z, const string& newName) {
    if (!enabled() || g_sim || y < dimensionMinY() || y > dimensionMaxY()) return;
    const bool wl = layer1Water(x, y, z);
    const bool canHold = classify(newName) & kWaterloggable;
    if (wl) {
        if (canHold) {
            auto it = here().l1.find(pack(x, y, z));
            if (it == here().l1.end() || it->second == airHash()) setLayer1(x, y, z, hashOf(fromDepth(Kind::Water, 0)));
        } else {
            here().orphans.push_back(pack(x, y, z));
        }
    } else if (canHold) {
        const Cell c = cellAt(x, y, z);                      // a block placed into a water SOURCE is waterlogged by it
        if (!c.inLayer1 && c.fluid.kind == Kind::Water && c.fluid.source()) setLayer1(x, y, z, hashOf(c.fluid));
    }
}

void tick() {
    if (!enabled()) return;
    const auto now = chrono::steady_clock::now();
    if (now - g_lastWake >= chrono::seconds(1)) {
        g_lastWake = now;
        for (int d = 0; d < kDimensionCount; d++) {
            DimensionScope scope(d);
            if (here().parkedCount) wakeParked();
        }
    }
    if (now - g_lastSave >= chrono::seconds(10)) { g_lastSave = now; if (pendingUpdates() || here().savedNonEmpty) save(); }
    if (!busy()) { g_last = now; return; }
    const auto step = chrono::milliseconds(50);
    int steps = 0;
    while (now - g_last >= step && steps < 4) {
        g_last += step;
        steps++;
        runTick();
        if (!busy()) break;
    }
    if (steps == 4) g_last = now;
}

// ---------------------------------------------------------------- persistence
static void saveDimension() {
    if (g_dir.empty()) return;
    resolveOrphans();
    flushQueuedUpdateBlocks();
    vector<uint64_t> cells;
    collectPending(cells);
    const string path = dimensionDir(g_dir, currentDimension()) + "/liquid_ticks.nbt";
    if (cells.empty()) {
        if (here().savedNonEmpty) removeFile(path);
        here().savedNonEmpty = false;
        return;
    }
    if (cells.size() > kMaxSavedCells) cells.resize(kMaxSavedCells);
    Tag bytes;
    bytes.type = 7;
    for (uint64_t k : cells) {
        int32_t v[3];
        unpack(k, v[0], v[1], v[2]);
        bytes.s.append(reinterpret_cast<const char*>(v), sizeof(v));
    }
    Tag root;
    root.type = 10;
    root.fields["Cells"] = bytes;
    here().savedNonEmpty = writeNbtFile(path, root);
}

static void loadDimension(const string& stateDir);

void save() {
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        saveDimension();
    }
}

void load(const string& stateDir) {
    g_dir = stateDir;
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        loadDimension(dimensionDir(stateDir, d));
    }
}

static void loadDimension(const string& stateDir) {
    makeDirs(stateDir);
    clearDimension();
    here().l1.clear(); here().l1Chunks.clear();
    here().l1Path = stateDir + "/liquid_layer1.bin";
    size_t records = 0;
    bool damaged = false;
    if (FILE* f = fopen(here().l1Path.c_str(), "rb")) {
        int32_t rec[4];
        for (;;) {
            const size_t n = fread(rec, 1, sizeof(rec), f);
            if (n == 0) break;
            if (n != sizeof(rec)) { damaged = true; break; }
            here().l1[pack(rec[0], rec[1], rec[2])] = rec[3];
            here().l1Chunks.insert(chunkKey(rec[0] >> 4, rec[2] >> 4));
            records++;
        }
        fclose(f);
    }
    if (damaged || records > here().l1.size()) {                 // rewrite with one record per cell
        const string tmp = here().l1Path + ".tmp";
        if (FILE* f = fopen(tmp.c_str(), "wb")) {
            for (const auto& e : here().l1) {
                int32_t x, y, z;
                unpack(e.first, x, y, z);
                int32_t rec[4] = {x, y, z, e.second};
                fwrite(rec, sizeof(rec), 1, f);
            }
            const bool ok = fclose(f) == 0;
            if (!ok || !replaceFile(tmp, here().l1Path)) removeFile(tmp);
        }
    }
    size_t resumed = 0;
    Tag root;
    if (readNbtFile(stateDir + "/liquid_ticks.nbt", root)) {
        const Tag* t = root.get("Cells");
        if (t && t->type == 7) {
            here().savedNonEmpty = true;
            for (size_t i = 0; i + 12 <= t->s.size() && resumed < kMaxSavedCells; i += 12) {
                int32_t v[3];
                memcpy(v, t->s.data() + i, 12);
                if (v[1] < dimensionMinY() || v[1] > dimensionMaxY()) continue;
                markCell(pack(v[0], v[1], v[2]));
                resumed++;
            }
        }
    }
    if (records || resumed)
        cout << "[Liquid] " << records << " waterlogging record(s), " << resumed << " unfinished flow update(s) restored\n";
}

// ---------------------------------------------------------------- waterlogging layer
bool chunkHasLayer1(int32_t cx, int32_t cz) { return !here().l1Chunks.empty() && here().l1Chunks.count(chunkKey(cx, cz)); }
bool layer1Override(int32_t x, int32_t y, int32_t z, int32_t& hash) {
    if (y < dimensionMinY() || y > dimensionMaxY()) return false;
    auto it = here().l1.find(pack(x, y, z));
    if (it == here().l1.end()) return false;
    hash = it->second;
    return true;
}

// ---------------------------------------------------------------- buckets
bool isWaterloggable(const string& n) { return classify(n) & kWaterloggable; }
Kind kindOfBlockName(const string& n) { return liquidKind(n); }

bool canPickUp(int32_t x, int32_t y, int32_t z, Kind& kind) {
    const Cell c = cellAt(x, y, z);
    if (c.fluid.kind == Kind::None || !c.fluid.source()) return false;
    kind = c.fluid.kind;
    return true;
}

bool pickUp(int32_t x, int32_t y, int32_t z, Kind& kind) {
    if (!canPickUp(x, y, z, kind)) return false;
    if (cellAt(x, y, z).inLayer1) setLayer1(x, y, z, airHash());
    else { setAir(x, y, z); flushUpdates(); }
    return true;
}

bool canPlace(Kind kind, int32_t x, int32_t y, int32_t z) {
    if (kind == Kind::Water && currentDimension() == kNether) return false;   // water cannot be poured there
    if (y < dimensionMinY() || y > dimensionMaxY() || kind == Kind::None) return false;
    const Cell c = cellAt(x, y, z);
    if (c.inLayer1) return false;
    if (kind == Kind::Water && classify(c.name) & kWaterloggable) return true;
    if (!c.hold) return false;
    return !(c.fluid.kind == kind && c.fluid.source());
}

bool place(Kind kind, int32_t x, int32_t y, int32_t z) {
    if (!canPlace(kind, x, y, z)) return false;
    const Cell c = cellAt(x, y, z);
    if (kind == Kind::Water && (classify(c.name) & kWaterloggable)) {
        setLayer1(x, y, z, hashOf(fromDepth(Kind::Water, 0)));
        return true;
    }
    if (c.washable) washAway(kind, x, y, z, c.name);
    setFluid(x, y, z, fromDepth(kind, 0));
    flushUpdates();
    return true;
}

}  // namespace liquid
