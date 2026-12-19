// Spawn point tests: level.dat spawn -> safe spot, on synthetic worlds (no map files needed).
// Optional: test_spawn <map.mcworld|folder> loads a real map and prints where players would spawn.
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/LevelDat.h"
#include "../LBBNet/World/NbtClassic.h"
#include "../LBBNet/World/SpawnPoint.h"
#include <climits>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <tuple>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

// A world defined by a base layout plus single-block overrides; counts block lookups.
struct World {
    function<string(int, int, int)> base;
    map<tuple<int, int, int>, string> over;
    mutable long lookups = 0;
    string at(int x, int y, int z) const {
        lookups++;
        auto it = over.find({x, y, z});
        return it != over.end() ? it->second : base(x, y, z);
    }
    void set(int x, int y, int z, const string& n) { over[{x, y, z}] = n; }
    void fill(int x0, int y0, int z0, int x1, int y1, int z1, const string& n) {
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) for (int z = z0; z <= z1; z++) set(x, y, z, n);
    }
    SpawnWorldView view() const {
        SpawnWorldView v;
        v.blockAt = [this](int32_t x, int32_t y, int32_t z) { return at(x, y, z); };
        return v;
    }
};
// Stone up to and including `top`, air above.
static World flat(int top) {
    World w;
    w.base = [top](int, int y, int) { return y <= top ? string("minecraft:stone") : string("minecraft:air"); };
    return w;
}
static double dist(const SpawnSpot& s, int x, int y, int z) {
    const double dx = s.x - x, dy = s.y - y, dz = s.z - z;
    return sqrt(dx * dx + dy * dy + dz * dz);
}

static void testBasics() {
    World w = flat(63);
    SpawnWorldView v = w.view();
    SpawnSpot s;

    // The level.dat spot is safe: used as is, after only three block lookups.
    w.lookups = 0;
    CHECK(findSafeSpawn(v, 5, 64, 5, true, s) == SpawnResult::Exact);
    CHECK(s.x == 5 && s.y == 64 && s.z == 5);
    CHECK(w.lookups == 3);

    // Inside solid rock / high in the air: the same column, nearest standing spot.
    CHECK(findSafeSpawn(v, 5, 40, 5, true, s) == SpawnResult::Moved && s.x == 5 && s.y == 64 && s.z == 5);
    CHECK(findSafeSpawn(v, 5, 250, 5, true, s) == SpawnResult::Moved && s.x == 5 && s.y == 64 && s.z == 5);

    // No SpawnY, or the vanilla "not set yet" 32767 / junk: the surface of the column.
    CHECK(findSafeSpawn(v, 5, 0, 5, false, s) == SpawnResult::Exact && s.x == 5 && s.y == 64 && s.z == 5);
    CHECK(findSafeSpawn(v, 5, 32767, 5, true, s) == SpawnResult::Exact && s.y == 64);
    CHECK(findSafeSpawn(v, 5, INT32_MIN, 5, true, s) == SpawnResult::Exact && s.y == 64);
    CHECK(findSafeSpawn(v, -7, -64, -9, true, s) == SpawnResult::Exact && s.x == -7 && s.y == 64 && s.z == -9);

    // Absurd coordinates are clamped to the world border, never overflow.
    CHECK(findSafeSpawn(v, INT32_MAX, 64, INT32_MIN, true, s) != SpawnResult::NoSafeSpot);
    CHECK(abs(int64_t(s.x)) <= 30000000 && abs(int64_t(s.z)) <= 30000000);
}

static void testUnsafeSpots() {
    SpawnSpot s;
    {   // lava under the spawn: step to the nearest safe neighbour
        World w = flat(63); w.set(5, 63, 5, "minecraft:lava");
        SpawnWorldView v = w.view();
        CHECK(findSafeSpawn(v, 5, 64, 5, true, s) == SpawnResult::Moved);
        CHECK(dist(s, 5, 64, 5) <= 1.01 && s.y == 64 && isSafeSpawnSpot(v, s.x, s.y, s.z));
    }
    {   // a pool: the nearest dry land
        World w = flat(63); w.fill(2, 60, 2, 8, 63, 8, "minecraft:water");
        SpawnWorldView v = w.view();
        CHECK(findSafeSpawn(v, 5, 64, 5, true, s) == SpawnResult::Moved);
        CHECK(dist(s, 5, 64, 5) <= 4.01 && isSafeSpawnSpot(v, s.x, s.y, s.z));
        CHECK(!isSafeSpawnSpot(v, 5, 64, 5));      // standing on water
        CHECK(!isSafeSpawnSpot(v, 5, 63, 5));      // swimming
    }
    {   // harmful floors, a web, fire at the feet
        for (const char* bad : {"minecraft:magma", "minecraft:cactus", "minecraft:campfire", "minecraft:powder_snow", "minecraft:web"}) {
            World w = flat(63); w.set(5, 63, 5, bad);
            CHECK(!isSafeSpawnSpot(w.view(), 5, 64, 5));
        }
        for (const char* bad : {"minecraft:fire", "minecraft:web", "minecraft:sweet_berry_bush", "minecraft:lava", "minecraft:water"}) {
            World w = flat(63); w.set(5, 64, 5, bad);
            CHECK(!isSafeSpawnSpot(w.view(), 5, 64, 5));
            World h = flat(63); h.set(5, 65, 5, bad);     // ... or at the head
            CHECK(!isSafeSpawnSpot(h.view(), 5, 64, 5));
        }
    }
    {   // a low ceiling
        World w = flat(63); w.set(5, 65, 5, "minecraft:stone");
        CHECK(!isSafeSpawnSpot(w.view(), 5, 64, 5));
        CHECK(findSafeSpawn(w.view(), 5, 64, 5, true, s) == SpawnResult::Moved && dist(s, 5, 64, 5) <= 1.01);
    }
    {   // block states we can't see are not guessed: unknown names are solid
        World w = flat(63); w.set(5, 63, 5, "mymod:thing");
        CHECK(isSafeSpawnSpot(w.view(), 5, 64, 5));   // fine to stand on
        World f = flat(63); f.set(5, 64, 5, "mymod:thing");
        CHECK(!isSafeSpawnSpot(f.view(), 5, 64, 5));  // not fine to stand in
        World e = flat(63); e.set(5, 64, 5, "");
        CHECK(!isSafeSpawnSpot(e.view(), 5, 64, 5));  // a nameless block is trusted for nothing
    }
}

static void testWalkThroughBlocks() {
    SpawnSpot s;
    for (const char* plant : {"minecraft:tall_grass", "minecraft:short_grass", "minecraft:tallgrass", "minecraft:red_flower",
                              "minecraft:poppy", "minecraft:white_carpet", "minecraft:oak_sign", "minecraft:torch",
                              "minecraft:hanging_roots", "minecraft:deadbush", "minecraft:vine"}) {
        World w = flat(63); w.set(5, 64, 5, plant);
        CHECK(findSafeSpawn(w.view(), 5, 64, 5, true, s) == SpawnResult::Exact);   // feet in a plant: the vanilla spawn
    }
    {   // standing on a carpet is fine; on a plant or a fence is not
        World w = flat(63); w.set(5, 64, 5, "minecraft:white_carpet");
        CHECK(isSafeSpawnSpot(w.view(), 5, 65, 5));
        World p = flat(63); p.set(5, 64, 5, "minecraft:poppy");
        CHECK(!isSafeSpawnSpot(p.view(), 5, 65, 5));
        World f = flat(63); f.set(5, 64, 5, "minecraft:oak_fence");
        CHECK(!isSafeSpawnSpot(f.view(), 5, 65, 5));
        World g = flat(63); g.set(5, 64, 5, "minecraft:oak_door");
        CHECK(!isSafeSpawnSpot(g.view(), 5, 65, 5));
    }
    {   // solid blocks that merely look like plants by name
        for (const char* solid : {"minecraft:redstone_ore", "minecraft:mushroom_stem", "minecraft:mangrove_roots",
                                  "minecraft:red_mushroom_block", "minecraft:flowering_azalea", "minecraft:candle_cake"}) {
            World w = flat(63); w.set(5, 64, 5, solid);
            CHECK(!isSafeSpawnSpot(w.view(), 5, 64, 5));
        }
    }
    {   // snow layers: can stand on one, not inside one (its height is not visible here)
        World w = flat(63); w.set(5, 64, 5, "minecraft:snow_layer");
        CHECK(!isSafeSpawnSpot(w.view(), 5, 64, 5));
        CHECK(isSafeSpawnSpot(w.view(), 5, 65, 5));
    }
}

static void testVerticalChoice() {
    SpawnSpot s;
    World w = flat(63); w.fill(-20, 100, -20, 20, 110, 20, "minecraft:stone");   // a roof over a big cave, and its top at 111
    SpawnWorldView v = w.view();
    CHECK(findSafeSpawn(v, 0, 80, 0, true, s) == SpawnResult::Moved && s.y == 64);   // nearest to the wanted height: the cave floor
    CHECK(findSafeSpawn(v, 0, 105, 0, true, s) == SpawnResult::Moved && s.y == 111); // ... or the roof
    CHECK(findSafeSpawn(v, 0, 0, 0, false, s) == SpawnResult::Exact && s.y == 111);  // no SpawnY: the highest surface
    // Bounds: no spot may need a floor below the world or a head above it.
    World lo = flat(-65); CHECK(!isSafeSpawnSpot(lo.view(), 0, -64, 0));
    World hi = flat(317); CHECK(isSafeSpawnSpot(hi.view(), 0, 318, 0));
    World top = flat(318); CHECK(!isSafeSpawnSpot(top.view(), 0, 319, 0));
}

static void testNothingNearby() {
    SpawnSpot s;
    {   // no ground anywhere, nothing else to try: last resort, flagged
        World w; w.base = [](int, int, int) { return string("minecraft:air"); };
        CHECK(findSafeSpawn(w.view(), 3, 64, 3, true, s) == SpawnResult::NoSafeSpot && s.x == 3 && s.y == 64 && s.z == 3);
        CHECK(findSafeSpawn(w.view(), 3, 0, 3, false, s) == SpawnResult::NoSafeSpot && s.y >= -63 && s.y <= 318);
    }
    {   // only lava
        World w; w.base = [](int, int y, int) { return y <= 63 ? string("minecraft:lava") : string("minecraft:air"); };
        CHECK(findSafeSpawn(w.view(), 0, 64, 0, true, s) == SpawnResult::NoSafeSpot);
    }
    {   // spawn over the void, but the map has a platform far away: found through the loaded chunks
        World w; w.base = [](int x, int y, int z) {
            return (x >= 160 && x < 176 && z >= 160 && z < 176 && y == 63) ? string("minecraft:stone") : string("minecraft:air");
        };
        SpawnWorldView v = w.view();
        v.topOfChunk = [](int32_t cx, int32_t cz) { return (cx == 10 && cz == 10) ? 63 : INT32_MIN; };
        v.nearestChunks = [](int32_t, int32_t, size_t, vector<pair<int32_t, int32_t>>& out) { out = {{10, 10}}; };
        CHECK(findSafeSpawn(v, 0, 64, 0, true, s) == SpawnResult::Moved);
        CHECK(s.x == 160 && s.y == 64 && s.z == 160);    // the platform corner closest to the wanted spot
        // An empty chunk list must not matter.
        v.nearestChunks = [](int32_t, int32_t, size_t, vector<pair<int32_t, int32_t>>& out) { out.clear(); };
        CHECK(findSafeSpawn(v, 0, 64, 0, true, s) == SpawnResult::NoSafeSpot);
        // Chunk coordinates from a damaged map must not overflow.
        v.nearestChunks = [](int32_t, int32_t, size_t, vector<pair<int32_t, int32_t>>& out) { out = {{INT32_MAX, INT32_MIN}}; };
        CHECK(findSafeSpawn(v, 0, 64, 0, true, s) == SpawnResult::NoSafeSpot);
    }
    {   // a throwing world is survived
        SpawnWorldView v;
        v.blockAt = [](int32_t, int32_t, int32_t) -> string { throw runtime_error("boom"); };
        CHECK(findSafeSpawn(v, 0, 64, 0, true, s) == SpawnResult::NoSafeSpot);
        CHECK(!isSafeSpawnSpot(v, 0, 64, 0));
        SpawnWorldView none;
        CHECK(findSafeSpawn(none, 0, 64, 0, true, s) == SpawnResult::NoSafeSpot);
    }
}

static void writeLevel(const fs::path& dir, bool withY, int x, int y, int z, bool truncate = false) {
    fs::create_directories(dir);
    vector<uint8_t> body;
    writeNbtCompoundStartClassic(body);
    writeNbtStringClassic(body, "LevelName", "t");
    writeNbtIntClassic(body, "SpawnX", x);
    if (withY) writeNbtIntClassic(body, "SpawnY", y);
    writeNbtIntClassic(body, "SpawnZ", z);
    writeNbtCompoundEndClassic(body);
    vector<uint8_t> out = {10, 0, 0, 0};
    const uint32_t n = uint32_t(body.size());
    for (int i = 0; i < 4; i++) out.push_back(uint8_t(n >> (8 * i)));
    out.insert(out.end(), body.begin(), body.end());
    if (truncate) out.resize(out.size() / 2);
    ofstream f(dir / "level.dat", ios::binary | ios::trunc);
    f.write(reinterpret_cast<const char*>(out.data()), streamsize(out.size()));
}

static void testWorldSpawn() {
    const fs::path root = fs::temp_directory_path() / "lbcore_spawn_test";
    fs::remove_all(root);
    int32_t x, y, z;
    World w = flat(63);
    auto blockAt = [&w](int32_t a, int32_t b, int32_t c) { return w.at(a, b, c); };

    // level.dat with a spawn: used, re-checked on every call, moved when players build over it, restored when they undo it.
    writeLevel(root / "a", true, 5, 64, 5);
    initWorldSpawn((root / "a").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 5 && y == 64 && z == 5);
    w.set(5, 65, 5, "minecraft:stone");                     // someone builds a ceiling over the spawn
    worldSpawn(x, y, z);
    CHECK(!(x == 5 && y == 64 && z == 5) && isSafeSpawnSpot(w.view(), x, y, z) && abs(x - 5) + abs(z - 5) <= 2);
    w.set(5, 65, 5, "minecraft:air");                       // ... and removes it again
    worldSpawn(x, y, z);
    CHECK(x == 5 && y == 64 && z == 5);
    float fx, fy, fz;
    worldSpawnFeet(fx, fy, fz);
    CHECK(fx == 5.5f && fy == 64.0f && fz == 5.5f);

    // No SpawnY: the surface of the spawn column.
    writeLevel(root / "b", false, -12, 0, 30);
    initWorldSpawn((root / "b").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == -12 && y == 64 && z == 30);

    // SpawnY 32767 (what vanilla writes before the first spawn search): the same.
    writeLevel(root / "c", true, 7, 32767, -3);
    initWorldSpawn((root / "c").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 7 && y == 64 && z == -3);

    // A level.dat that points into solid rock.
    writeLevel(root / "d", true, 1, 10, 1);
    initWorldSpawn((root / "d").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 1 && y == 64 && z == 1);

    // Missing and damaged level.dat: logged, then the surface near 0,0 -- never a crash.
    fs::create_directories(root / "e");
    initWorldSpawn((root / "e").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 0 && y == 64 && z == 0);
    writeLevel(root / "f", true, 9, 64, 9, /*truncate=*/true);
    initWorldSpawn((root / "f").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 0 && y == 64 && z == 0);
    initWorldSpawn((root / "does_not_exist").string(), blockAt);
    worldSpawn(x, y, z);
    CHECK(x == 0 && y == 64 && z == 0);

    fs::remove_all(root);
}

int main(int argc, char** argv) {
    testBasics();
    testUnsafeSpots();
    testWalkThroughBlocks();
    testVerticalChoice();
    testNothingNearby();
    testWorldSpawn();

    if (argc > 1) {   // a real map: where would players spawn?
        try {
            loadImportedWorld(argv[1]);
        } catch (const exception& e) {
            printf("cannot load %s: %s\n", argv[1], e.what());
            return 1;
        }
        int32_t lx, ly, lz; bool hasY;
        const bool have = importedLevelSpawn(lx, ly, lz, hasY);
        printf("level.dat spawn: %s (%d, %d, %d) hasY=%d\n", have ? "present" : "missing", lx, ly, lz, hasY);
        initWorldSpawn("", [](int32_t x, int32_t y, int32_t z) { string n; int32_t h; importedBlockAt(x, y, z, n, h); return n; });
        int32_t x, y, z;
        worldSpawn(x, y, z);
        string below, feet, head; int32_t h;
        importedBlockAt(x, y - 1, z, below, h); importedBlockAt(x, y, z, feet, h); importedBlockAt(x, y + 1, z, head, h);
        printf("players spawn at %d %d %d: floor %s, feet %s, head %s\n", x, y, z, below.c_str(), feet.c_str(), head.c_str());
    }
    printf(failures ? "%d FAILURES\n" : "spawn tests passed\n", failures);
    return failures != 0;
}
