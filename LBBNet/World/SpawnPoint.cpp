#include "SpawnPoint.h"
#include "Dimension.h"
#include "ImportedWorld.h"
#include "LevelDat.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <unordered_map>

using namespace std;

namespace {

constexpr int kNearRadius = 32;          // blocks around the wanted column that are searched exactly
constexpr size_t kFarChunks = 64;        // loaded chunks tried, nearest first, if that finds nothing
constexpr int64_t kWorldLimit = 30000000; // Bedrock's world border; keeps all coordinate maths inside int32

// ---------------------------------------------------------------------------------------------------------
// What a player can stand in / on. Decided from the block's NAME only (block states are not needed for a
// conservative answer). Unknown names count as ordinary solid blocks: fine to stand on, never to stand in.
// The lists mirror blockIsPassable() in BlockPlacement.cpp, kept separate so this module has no dependencies
// beyond "what block is here".
// ---------------------------------------------------------------------------------------------------------
enum : uint8_t {
    kAir = 1,       // nothing at all
    kFeetOk = 2,    // a player can stand inside it: air, or a harmless block without collision (plants, carpet, ...)
    kFloorOk = 4,   // a player can stand on top of it
};

string bare(const string& n) { return n.compare(0, 10, "minecraft:") == 0 ? n.substr(10) : n; }

bool inList(const string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++) if (s == list[i]) return true;
    return false;
}
bool hasAny(const string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++) if (s.find(list[i]) != string::npos) return true;
    return false;
}
#define IN_LIST(s, arr) inList((s), (arr), sizeof(arr) / sizeof((arr)[0]))
#define HAS_ANY(s, arr) hasAny((s), (arr), sizeof(arr) / sizeof((arr)[0]))

bool isLiquid(const string& s) {
    static const char* k[] = {"water", "flowing_water", "lava", "flowing_lava"};
    return IN_LIST(s, k);
}

// Hurts, kills or traps a player standing in it or on it.
bool isHarmful(const string& s) {
    static const char* k[] = {"lava", "flowing_lava", "fire", "soul_fire", "magma", "magma_block", "cactus", "campfire",
                              "soul_campfire", "sweet_berry_bush", "wither_rose", "powder_snow", "bubble_column", "web",
                              "cobweb", "pointed_dripstone", "nether_portal", "portal", "end_portal", "end_gateway",
                              "lava_cauldron"};
    return IN_LIST(s, k);
}

// No collision box: a player walks through it (so it can hold their feet/head, but not carry them).
bool isSoft(const string& s) {
    static const char* exact[] = {"short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "deadbush", "dead_bush",
                                  "vine", "light_block", "seagrass", "hanging_roots", "glow_lichen", "sculk_vein",
                                  "structure_void", "double_plant", "yellow_flower", "red_flower", "reeds", "sugar_cane"};
    if (IN_LIST(s, exact)) return true;
    static const char* contains[] = {"torch", "sapling", "flower", "tulip", "orchid", "allium", "azure_bluet", "cornflower",
                                     "poppy", "dandelion", "lily", "carpet", "button", "lever", "sign", "rail", "ladder",
                                     "banner", "candle", "tripwire", "redstone_wire", "repeater", "comparator",
                                     "pressure_plate", "mushroom", "crop", "wheat", "seeds", "sprouts", "roots",
                                     "coral_fan", "pink_petals", "propagule", "rose", "peony", "lilac", "sunflower"};
    if (!HAS_ANY(s, contains)) return false;
    // Solid blocks whose names merely contain one of the words above.
    static const char* solid[] = {"block", "mushroom_stem", "mangrove_roots", "flowering", "flower_pot", "cake", "redstone_ore",
                                  "redstone_lamp", "ore"};
    return !HAS_ANY(s, solid);
}

// Has collision but is a bad place to stand: thin, tiny, or something you slip off.
bool isThin(const string& s) {
    static const char* k[] = {"fence", "_wall", "pane", "iron_bars", "chain", "lantern", "end_rod", "lightning_rod",
                              "scaffolding", "door", "bell", "brewing_stand"};
    return HAS_ANY(s, k);
}

uint8_t classifyUncached(const string& raw) {
    const string s = bare(raw);
    if (s.empty()) return 0;                                  // no name at all: trust nothing
    if (s == "air" || s == "cave_air" || s == "void_air") return kAir | kFeetOk;
    if (isLiquid(s) || isHarmful(s)) return 0;
    const bool soft = isSoft(s);
    uint8_t f = 0;
    if (soft) f |= kFeetOk;
    if (!isThin(s) && (!soft || s.find("carpet") != string::npos)) f |= kFloorOk;
    return f;
}

uint8_t classify(const string& raw) {
    static thread_local unordered_map<string, uint8_t> cache;
    auto it = cache.find(raw);
    if (it != cache.end()) return it->second;
    const uint8_t f = classifyUncached(raw);
    if (cache.size() < 50000) cache.emplace(raw, f);          // names come from a fixed registry; the cap is only a guard
    return f;
}

uint8_t classAt(const SpawnWorldView& w, int32_t x, int32_t y, int32_t z) { return classify(w.blockAt(x, y, z)); }

// ---------------------------------------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------------------------------------
int32_t chunkOf(int32_t v) { return v >> 4; }   // floor for negatives too (arithmetic shift)

// Highest y worth scanning in column x,z (the spot standing on the highest possible block), or false if the
// column has nothing at all.
bool columnTop(const SpawnWorldView& w, int32_t x, int32_t z, int32_t& top) {
    top = w.maxY - 1;
    if (w.topOfChunk) {
        const int32_t t = w.topOfChunk(chunkOf(x), chunkOf(z));
        if (t == INT32_MIN) return false;
        top = int32_t(min<int64_t>(top, int64_t(t) + 1));
    }
    return top > w.minY;
}

// The best safe standing spot in column x,z: with `hasY` the one closest to ty, else the highest.
bool bestSpotInColumn(const SpawnWorldView& w, int32_t x, int32_t z, int32_t ty, bool hasY, int32_t& outY) {
    int32_t top;
    if (!columnTop(w, x, z, top)) return false;
    uint8_t head = classAt(w, x, top + 1, z);
    uint8_t feet = classAt(w, x, top, z);
    bool found = false;
    int32_t bestDist = 0;
    for (int32_t y = top; y > w.minY; y--) {
        if (found && int64_t(ty) - y > bestDist) break;       // only getting further from ty from here on
        const uint8_t floor = classAt(w, x, y - 1, z);
        if ((floor & kFloorOk) && (feet & kFeetOk) && (head & kFeetOk)) {
            if (!hasY) { outY = y; return true; }
            const int32_t d = int32_t(llabs(int64_t(y) - ty));
            if (!found || d < bestDist) { found = true; bestDist = d; outY = y; }
        }
        head = feet;
        feet = floor;
    }
    return found;
}

// Where to put someone when nothing is safe: the wanted spot itself, or the top of the wanted column.
int32_t lastResortY(const SpawnWorldView& w, int32_t x, int32_t z, int32_t ty, bool hasY) {
    if (hasY) return ty;
    int32_t top;
    if (columnTop(w, x, z, top)) {
        for (int32_t y = top + 1; y > w.minY; y--)
            if (!(classAt(w, x, y, z) & kAir)) return min(y + 1, w.maxY - 1);
    }
    return min<int32_t>(max<int32_t>(64, w.minY + 1), w.maxY - 1);
}

}  // namespace

bool isSafeSpawnSpot(const SpawnWorldView& w, int32_t x, int32_t y, int32_t z) {
    if (!w.blockAt || y <= w.minY || y >= w.maxY) return false;  // needs a floor block below and a head block above
    try {
        return (classAt(w, x, y - 1, z) & kFloorOk) && (classAt(w, x, y, z) & kFeetOk) && (classAt(w, x, y + 1, z) & kFeetOk);
    } catch (...) {
        return false;
    }
}

SpawnResult findSafeSpawn(const SpawnWorldView& w, int32_t tx, int32_t ty, int32_t tz, bool hasY, SpawnSpot& out) {
    tx = int32_t(max<int64_t>(-kWorldLimit, min<int64_t>(kWorldLimit, tx)));
    tz = int32_t(max<int64_t>(-kWorldLimit, min<int64_t>(kWorldLimit, tz)));
    const bool yValid = hasY && ty > w.minY && ty < w.maxY;   // 32767 ("not set yet") and other junk count as no Y
    out = {tx, yValid ? ty : 0, tz};
    if (!w.blockAt || w.maxY - w.minY < 3) { out.y = max<int32_t>(w.minY + 1, min<int32_t>(64, w.maxY - 1)); return SpawnResult::NoSafeSpot; }
    try {
        if (yValid && isSafeSpawnSpot(w, tx, ty, tz)) return SpawnResult::Exact;

        // 1) Everything within kNearRadius blocks, nearest first (square rings; each ring is at least d away).
        bool found = false;
        int64_t bestScore = INT64_MAX;
        SpawnSpot best;
        for (int d = 0; d <= kNearRadius; d++) {
            if (found && int64_t(d) * d > bestScore) break;
            for (int dz = -d; dz <= d; dz++) {
                const int step = (dz == -d || dz == d) ? 1 : 2 * d;   // inner rows only have their two end cells
                for (int dx = -d; dx <= d; dx += step) {
                    const int32_t x = tx + dx, z = tz + dz;
                    int32_t y;
                    if (!bestSpotInColumn(w, x, z, ty, yValid, y)) continue;
                    const int64_t dy = yValid ? int64_t(y) - ty : 0;
                    const int64_t score = int64_t(dx) * dx + int64_t(dz) * dz + dy * dy;
                    if (score < bestScore) { bestScore = score; best = {x, y, z}; found = true; }
                }
            }
        }
        if (found) {
            out = best;
            const bool same = best.x == tx && best.z == tz && (!yValid || best.y == ty);
            return same ? SpawnResult::Exact : SpawnResult::Moved;
        }

        // 2) Nothing nearby (void, water, outside the map): the nearest loaded chunk that has a safe spot.
        if (w.nearestChunks) {
            vector<pair<int32_t, int32_t>> chunks;
            w.nearestChunks(tx, tz, kFarChunks, chunks);
            for (const auto& c : chunks) {
                if (llabs(int64_t(c.first) * 16) > kWorldLimit || llabs(int64_t(c.second) * 16) > kWorldLimit) continue;
                bool chunkFound = false;
                int64_t chunkBest = INT64_MAX;
                for (int i = 0; i < 256; i++) {
                    const int32_t x = c.first * 16 + (i & 15), z = c.second * 16 + (i >> 4);
                    int32_t y;
                    if (!bestSpotInColumn(w, x, z, ty, yValid, y)) continue;
                    const int64_t dx = int64_t(x) - tx, dz = int64_t(z) - tz, dy = yValid ? int64_t(y) - ty : 0;
                    const int64_t score = dx * dx + dz * dz + dy * dy;
                    if (score < chunkBest) { chunkBest = score; best = {x, y, z}; chunkFound = true; }
                }
                if (chunkFound) { out = best; return SpawnResult::Moved; }
            }
        }

        out.y = lastResortY(w, tx, tz, ty, yValid);
    } catch (const exception& e) {
        cout << "[Spawn] ERROR while searching for a safe spawn: " << e.what() << "\n";
        out.y = yValid ? ty : max<int32_t>(w.minY + 1, min<int32_t>(64, w.maxY - 1));
    } catch (...) {
        cout << "[Spawn] ERROR while searching for a safe spawn (unknown exception)\n";
        out.y = yValid ? ty : max<int32_t>(w.minY + 1, min<int32_t>(64, w.maxY - 1));
    }
    return SpawnResult::NoSafeSpot;
}

// ---------------------------------------------------------------------------------------------------------
// The server's world spawn
// ---------------------------------------------------------------------------------------------------------
namespace {

mutex g_mu;
bool g_init = false;
SpawnWorldView g_view;
int32_t g_tx = 0, g_ty = 0, g_tz = 0;   // what level.dat asks for (or 0,0 when it asks for nothing)
bool g_hasY = false;                    // ...and whether it asked for a height
bool g_haveTarget = false;              // level.dat had a usable spawn at all
SpawnSpot g_cur;
bool g_curSafe = false;
chrono::steady_clock::time_point g_lastSearch;

string spot(int32_t x, int32_t y, int32_t z) { return "(" + to_string(x) + ", " + to_string(y) + ", " + to_string(z) + ")"; }

string wanted() {
    if (!g_haveTarget) return "level.dat has no usable spawn";
    return "level.dat spawn " + (g_hasY ? spot(g_tx, g_ty, g_tz) : "x=" + to_string(g_tx) + " z=" + to_string(g_tz) + " (no SpawnY)");
}

void resolveLocked() {
    SpawnSpot s;
    const SpawnResult r = findSafeSpawn(g_view, g_tx, g_ty, g_tz, g_hasY, s);
    g_cur = s;
    g_curSafe = (r != SpawnResult::NoSafeSpot);
    g_lastSearch = chrono::steady_clock::now();
    switch (r) {
        case SpawnResult::Exact:
            cout << "[Spawn] " << wanted() << " -> using " << spot(s.x, s.y, s.z) << (g_hasY ? " (safe as is)" : " (surface of that column)") << "\n";
            break;
        case SpawnResult::Moved:
            cout << "[Spawn] " << wanted() << " is " << (g_haveTarget ? "unsafe or unusable" : "missing")
                 << " -> using the nearest safe spot " << spot(s.x, s.y, s.z) << "\n";
            break;
        case SpawnResult::NoSafeSpot:
            cout << "[Spawn] WARNING: " << wanted() << " and no safe spot was found near it (or in the nearest loaded chunks); "
                 << "players will be placed at " << spot(s.x, s.y, s.z) << " anyway\n";
            break;
    }
}

}  // namespace

void initWorldSpawn(const string& worldPath, const SpawnBlockFn& blockAt, const function<bool(int32_t, int32_t)>& chunkEdited) {
    DimensionScope overworld(kOverworld);   // the world spawn is always there
    lock_guard<mutex> lock(g_mu);
    g_view = SpawnWorldView();
    g_view.blockAt = blockAt;
    g_haveTarget = false;
    g_hasY = false;
    g_tx = g_ty = g_tz = 0;

    if (importedWorldActive()) {
        g_haveTarget = importedLevelSpawn(g_tx, g_ty, g_tz, g_hasY);
        g_view.topOfChunk = [chunkEdited, maxY = g_view.maxY](int32_t cx, int32_t cz) -> int32_t {
            if (chunkEdited && chunkEdited(cx, cz)) return maxY;   // players built here, whatever the map holds
            const int top = importedTopSubChunk(cx, cz);
            return top < -4 ? INT32_MIN : top * 16 + 15;
        };
        g_view.nearestChunks = importedNearestChunks;
    } else {
        const LevelDatInfo info = readLevelDat(worldPath);
        if (info.valid && info.hasSpawnXZ) {
            g_haveTarget = true;
            g_tx = info.spawnX; g_tz = info.spawnZ;
            g_hasY = info.hasSpawnY;
            g_ty = info.spawnY;
        } else if (info.valid) {
            cout << "[Spawn] " << worldPath << "/level.dat has no SpawnX/SpawnZ\n";
        }
    }
    if (g_hasY && !(g_ty > g_view.minY && g_ty < g_view.maxY)) {
        cout << "[Spawn] level.dat SpawnY=" << g_ty << " is outside the world (the game uses 32767 for \"not set yet\"); "
             << "using the surface of the spawn column\n";
        g_hasY = false;
    }
    g_init = true;
    resolveLocked();
}

void worldSpawn(int32_t& x, int32_t& y, int32_t& z) {
    DimensionScope overworld(kOverworld);   // the world spawn is always there
    lock_guard<mutex> lock(g_mu);
    if (!g_init) {   // never initialised (should not happen in the server): behave like before this module existed
        if (importedWorldActive()) importedSpawn(x, y, z);
        else { x = 0; y = 4; z = 0; }
        return;
    }
    try {
        const bool atTarget = g_cur.x == g_tx && g_cur.y == g_ty && g_cur.z == g_tz;
        if (g_hasY && !atTarget && isSafeSpawnSpot(g_view, g_tx, g_ty, g_tz)) {
            // The wanted spot became safe again (players rebuilt it): go back to exactly what level.dat says.
            g_cur = {g_tx, g_ty, g_tz};
            g_curSafe = true;
            cout << "[Spawn] The level.dat spawn " << spot(g_tx, g_ty, g_tz) << " is safe again -> using it\n";
        } else if (g_curSafe && !isSafeSpawnSpot(g_view, g_cur.x, g_cur.y, g_cur.z)) {
            cout << "[Spawn] The spawn " << spot(g_cur.x, g_cur.y, g_cur.z) << " is no longer safe (blocks changed) -> searching again\n";
            resolveLocked();
        } else if (!g_curSafe && chrono::steady_clock::now() - g_lastSearch > chrono::seconds(30)) {
            resolveLocked();   // nothing was safe last time; look again now and then, not on every call
        }
    } catch (const exception& e) {
        cout << "[Spawn] ERROR while checking the spawn: " << e.what() << "\n";
    } catch (...) {
        cout << "[Spawn] ERROR while checking the spawn (unknown exception)\n";
    }
    x = g_cur.x; y = g_cur.y; z = g_cur.z;
}

void worldSpawnFeet(float& x, float& feetY, float& z) {
    DimensionScope overworld(kOverworld);   // the world spawn is always there
    int32_t bx, by, bz;
    worldSpawn(bx, by, bz);
    x = bx + 0.5f;
    feetY = float(by);
    z = bz + 0.5f;
}
