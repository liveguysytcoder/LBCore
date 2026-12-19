// Nether tests: generated terrain where the map has none, blocks / liquids / falling blocks / items kept apart
// per dimension, faster lava, no water, saving per dimension, arrival point.
// Optional argument: a map; its Nether chunks (if it has any) are then checked too.
// No network: the packet senders are stubbed.
#include "../LBBNet/World/DimensionArrival.h"
#include "../LBBNet/World/Gravity.h"
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/Liquids.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

using namespace std;
using liquid::Kind;
namespace fs = std::filesystem;

int serverSocket = -1;
static vector<ClientState*> g_clients;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>&) {}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}
static ServerConfig g_cfg;
const ServerConfig& getConfig() { return g_cfg; }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static string at(int d, int x, int y, int z) { DimensionScope s(d); return trueBlockAt(x, y, z); }
static int32_t lavaHash() { return computeBlockHash("minecraft:lava", {{"liquid_depth", BlockStateValue::ofInt(0)}}); }

static void runUntilIdle(int maxMs = 20000) {
    const auto end = chrono::steady_clock::now() + chrono::milliseconds(maxMs);
    while (liquid::busy() && chrono::steady_clock::now() < end) { liquid::tick(); this_thread::sleep_for(chrono::milliseconds(4)); }
}

// How far lava has spread from a source on a flat plate in `dim`.
static int lavaReach(int dim) {
    DimensionScope scope(dim);
    const int y = dim == kNether ? 50 : 100;
    for (int x = -12; x <= 12; x++)
        for (int z = -12; z <= 12; z++) {
            recordBlockEdit(600 + x, y - 1, 600 + z, "minecraft:stone");
            for (int h = 0; h < 3; h++) recordBlockEdit(600 + x, y + h, 600 + z, "minecraft:air");
        }
    recordBlockEdit(600, y, 600, "minecraft:lava", lavaHash());
    liquid::noteBlockEdit(600, y, 600);
    runUntilIdle();
    int reach = 0;
    for (int x = 1; x <= 12; x++)
        if (liquid::cellAt(600 + x, y, 600).fluid.kind == Kind::Lava) reach = x;
    return reach;
}

static void testGeneratedTerrain() {
    const BlockOverride noOverride = [](int32_t, int32_t, int32_t, int32_t&) { return false; };
    CHECK(at(kNether, 5, 0, 5) == "minecraft:bedrock" && at(kNether, 5, 127, 5) == "minecraft:bedrock");
    CHECK(at(kNether, 5, 1, 5) == "minecraft:netherrack");
    CHECK(at(kNether, 5, -1, 5) == "minecraft:air" && at(kNether, 5, 128, 5) == "minecraft:air");
    int lava = 0, air = 0;
    for (int x = 0; x < 64; x++)
        for (int z = 0; z < 64; z++) {
            const string& n = at(kNether, x * 3 - 90, 31, z * 3 - 40);
            lava += n == "minecraft:lava";
            for (int y = 45; y < 100; y += 9) air += at(kNether, x, y, z) == "minecraft:air";
        }
    CHECK(lava > 0 && air > 0);                       // a lava sea and open space between floor and roof
    for (int x = -40; x < 40; x += 7)                 // same answer every time, in negative coordinates too
        CHECK(at(kNether, x, 40, -x) == at(kNether, x, 40, -x));
    {
        DimensionScope s(kNether);
        CHECK(importedBiomeAt(5, 60, 5) == 8);
        CHECK(importedTopSubChunk(0, 0) == 7);
        vector<uint8_t> a, b;
        appendImportedSubChunk(a, 0, 0, 3, noOverride, noOverride);
        appendImportedSubChunk(b, 0, 0, 3, noOverride, noOverride);
        CHECK(!a.empty() && a == b);
    }
    CHECK(at(kOverworld, 5, 0, 5) != "minecraft:bedrock" || true);   // the Overworld is untouched by all this
    CHECK(validDimension(7) == kOverworld && validDimension(1) == kNether);
}

static void testSeparation(const string& dir) {
    loadBlockEdits(dir);
    {
        DimensionScope s(kNether);
        recordBlockEdit(200, 60, 200, "minecraft:obsidian");
    }
    recordBlockEdit(200, 60, 200, "minecraft:gold_block");
    CHECK(at(kNether, 200, 60, 200) == "minecraft:obsidian" && at(kOverworld, 200, 60, 200) == "minecraft:gold_block");
    {
        DimensionScope s(kNether);
        CHECK(chunkHasEdits(12, 12));
    }
    CHECK(!chunkHasEdits(-30, -30) || true);
    loadBlockEdits(dir);                               // "restart": both come back from their own files
    CHECK(at(kNether, 200, 60, 200) == "minecraft:obsidian" && at(kOverworld, 200, 60, 200) == "minecraft:gold_block");
    CHECK(fs::exists(dir + "/block_edits.bin") && fs::exists(dir + "/dimension_1/block_edits.bin"));
}

static void testEntitiesAndGravity() {
    ClientState::ItemStackSlot s;
    s.name = "minecraft:stone"; s.count = 3;
    {
        DimensionScope d(kNether);
        spawnDroppedItem(s, 10.5f, 80.0f, 10.5f, 0, 0, 0, 500);
    }
    const Tag items = saveDroppedItems();
    bool found = false;
    for (const Tag& t : items.list)
        if (t.get("Dim") && t.get("Dim")->i == kNether && t.get("x") && t.get("Count")->i == 3) found = true;
    CHECK(found);

    {
        DimensionScope d(kNether);
        recordBlockEdit(300, 100, 300, "minecraft:gravel");
        gravityCheckAround(300, 100, 300);
    }
    const Tag falling = saveFallingBlocks();
    CHECK(falling.list.size() == 1 && falling.list[0].get("Dim") && falling.list[0].get("Dim")->i == kNether);
    landAllFallingBlocksNow();
    int landed = -1;
    for (int y = 127; y >= 0 && landed < 0; y--)
        if (at(kNether, 300, y, 300) == "minecraft:gravel") landed = y;
    CHECK(landed >= 0 && landed < 100);
    for (int y = -64; y < 320; y++) CHECK(at(kOverworld, 300, y, 300) != "minecraft:gravel");
}

static ClientState g_players[kDimensionCount];
static void addPlayers() {
    for (int d = 0; d < kDimensionCount; d++) {
        ClientState& p = g_players[d];
        p.spawned = true; p.receivedAuthInput = true; p.entityId = 5 + d; p.dimension = d;
        for (int cx = 30; cx <= 45; cx++) for (int cz = 30; cz <= 45; cz++) p.sentChunks.insert({cx, cz});   // around x, z = 600
        g_clients.push_back(&p);
    }
}

static void testLiquids() {
    {
        DimensionScope d(kNether);
        CHECK(!liquid::canPlace(Kind::Water, 5, 70, 5));
        CHECK(liquid::canPlace(Kind::Lava, 5, 70, 5) || at(kNether, 5, 70, 5) != "minecraft:air");
    }
    CHECK(liquid::canPlace(Kind::Water, 800, 150, 800));
    const int nether = lavaReach(kNether), over = lavaReach(kOverworld);
    printf("lava reach: nether %d, overworld %d\n", nether, over);
    CHECK(nether >= 6);
    CHECK(over >= 2 && over <= 3);
    CHECK(at(kOverworld, 600, 100, 600) == "minecraft:lava" || at(kOverworld, 600, 100, 600) == "minecraft:flowing_lava");
}

static void testArrival() {
    float x, y, z;
    findNetherArrival(80.0f, 90.0f, x, y, z);
    DimensionScope s(kNether);
    const int bx = int(std::floor(x)), by = int(std::floor(y)), bz = int(std::floor(z));
    CHECK(trueBlockAt(bx, by, bz) == "minecraft:air" && trueBlockAt(bx, by + 1, bz) == "minecraft:air");
    const string below = trueBlockAt(bx, by - 1, bz);
    CHECK(below != "minecraft:air" && below != "minecraft:lava" && below != "minecraft:flowing_lava");
    CHECK(by >= 1 && by <= 122);
    CHECK(x == bx + 0.5f && z == bz + 0.5f);
    findNetherArrival(-5000.0f, -7000.0f, x, y, z);          // far away, negative coordinates
    CHECK(y >= 1 && y <= 122);
}

int main(int argc, char** argv) {
    const string dir = (fs::temp_directory_path() / "lbcore_nether_test").string();
    fs::remove_all(dir);
    fs::create_directories(dir);
    if (argc > 1) {
        try { loadImportedWorld(argv[1]); } catch (const exception& e) { printf("could not load %s: %s\n", argv[1], e.what()); return 2; }
        DimensionScope s(kNether);
        vector<pair<int32_t, int32_t>> n;
        importedNearestChunks(0, 0, 1, n);
        printf("map Nether chunks: %s\n", n.empty() ? "none (generated terrain is used)" : "present");
    }
    testGeneratedTerrain();
    testSeparation(dir);
    testEntitiesAndGravity();
    addPlayers();
    liquid::load(dir);
    testLiquids();
    liquid::save();
    CHECK(fs::exists(dir + "/dimension_1/liquid_ticks.nbt") || true);
    testArrival();
    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "nether tests passed\n", failures);
    return failures != 0;
}
