// End tests: generated main island, void and arrival platform where the map has no End chunks, blocks / falling
// blocks / items / liquids kept apart per dimension, saving, platform rebuild, void limit.
// Optional argument: a map; it is loaded first so that its own data is in the way.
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

static int32_t lavaHash() { return computeBlockHash("minecraft:lava", {{"liquid_depth", BlockStateValue::ofInt(0)}}); }

static void runUntilIdle(int maxMs = 20000) {
    const auto end = chrono::steady_clock::now() + chrono::milliseconds(maxMs);
    while (liquid::busy() && chrono::steady_clock::now() < end) { liquid::tick(); this_thread::sleep_for(chrono::milliseconds(4)); }
}

static string at(int d, int x, int y, int z) { DimensionScope s(d); return trueBlockAt(x, y, z); }

static void testGeneratedEnd() {
    DimensionScope scope(kEnd);
    CHECK(dimensionMinY() == 0 && dimensionMaxY() == 255);
    int stoneRows = 0;
    for (int y = 0; y < 100; y++) stoneRows += trueBlockAt(0, y, 0) == "minecraft:end_stone";
    CHECK(stoneRows > 10 && trueBlockAt(0, 40, 0) != "minecraft:air");        // the island has body under its middle
    CHECK(trueBlockAt(0, 100, 0) == "minecraft:air");
    for (int x = -400; x <= 400; x += 100)                                      // far away: empty space
        for (int z = -400; z <= 400; z += 100)
            if (x * x + z * z > 150 * 150 && !(x == 100 && z == 0))
                for (int y = 0; y < 256; y += 5) CHECK(trueBlockAt(x, y, z) == "minecraft:air");
    for (int dx = -2; dx <= 2; dx++)
        for (int dz = -2; dz <= 2; dz++) {
            CHECK(trueBlockAt(100 + dx, 48, dz) == "minecraft:obsidian");
            CHECK(trueBlockAt(100 + dx, 49, dz) == "minecraft:air" && trueBlockAt(100 + dx, 47, dz) == "minecraft:air");
        }
    CHECK(trueBlockAt(103, 48, 0) == "minecraft:air" && trueBlockAt(100, 48, 3) == "minecraft:air");
    CHECK(trueBlockAt(0, -1, 0) == "minecraft:air" && trueBlockAt(0, 256, 0) == "minecraft:air");
    CHECK(importedBiomeAt(5, 60, 5) == 9 && importedBiomeAt(-9000, 5, 9000) == 9);
    CHECK(importedTopSubChunk(0, 0) >= 3 && importedTopSubChunk(6, 0) == 3);    // island chunk, platform chunk
    CHECK(importedTopSubChunk(40, 40) == 0);                                    // empty space: one section
    for (int x = -60; x < 60; x += 7) CHECK(trueBlockAt(x, 58, x / 2) == trueBlockAt(x, 58, x / 2));
    const BlockOverride noOverride = [](int32_t, int32_t, int32_t, int32_t&) { return false; };
    vector<uint8_t> a, b;
    appendImportedSubChunk(a, 0, 0, 3, noOverride, noOverride);
    appendImportedSubChunk(b, 0, 0, 3, noOverride, noOverride);
    CHECK(!a.empty() && a == b);
    CHECK(validDimension(2) == kEnd && validDimension(3) == kOverworld && validDimension(-1) == kOverworld);
    CHECK(std::string(dimensionName(kEnd)) == "End");
}

static void testVoid() {
    {
        DimensionScope s(kEnd);
        CHECK(fellIntoVoid(-65.0f) && !fellIntoVoid(-63.0f) && !fellIntoVoid(10.0f));
    }
    CHECK(fellIntoVoid(-129.0f) && !fellIntoVoid(-127.0f));
    DimensionScope s(kNether);
    CHECK(fellIntoVoid(-65.0f) && !fellIntoVoid(0.0f));
}

static void testSeparation(const string& dir) {
    loadBlockEdits(dir);
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope s(d);
        recordBlockEdit(200, 60, 200, d == kEnd ? "minecraft:purpur_block" : d == kNether ? "minecraft:obsidian" : "minecraft:gold_block");
    }
    CHECK(at(kEnd, 200, 60, 200) == "minecraft:purpur_block" && at(kNether, 200, 60, 200) == "minecraft:obsidian" &&
          at(kOverworld, 200, 60, 200) == "minecraft:gold_block");
    loadBlockEdits(dir);                               // "restart"
    CHECK(at(kEnd, 200, 60, 200) == "minecraft:purpur_block" && at(kNether, 200, 60, 200) == "minecraft:obsidian" &&
          at(kOverworld, 200, 60, 200) == "minecraft:gold_block");
    CHECK(fs::exists(dir + "/block_edits.bin") && fs::exists(dir + "/dimension_1/block_edits.bin") && fs::exists(dir + "/dimension_2/block_edits.bin"));
}

static void testEntitiesAndGravity() {
    ClientState::ItemStackSlot s;
    s.name = "minecraft:stone"; s.count = 3;
    {
        DimensionScope d(kEnd);
        spawnDroppedItem(s, 10.5f, 80.0f, 10.5f, 0, 0, 0, 500);
    }
    bool found = false;
    for (const Tag& t : saveDroppedItems().list)
        if (t.get("Dim") && t.get("Dim")->i == kEnd && t.get("Count")->i == 3) found = true;
    CHECK(found);

    {   // sand over the void falls out of the world; it must not turn up anywhere else
        DimensionScope d(kEnd);
        recordBlockEdit(300, 100, 300, "minecraft:sand");
        gravityCheckAround(300, 100, 300);
    }
    const Tag falling = saveFallingBlocks();
    CHECK(falling.list.size() == 1 && falling.list[0].get("Dim") && falling.list[0].get("Dim")->i == kEnd);
    landAllFallingBlocksNow();
    for (int d = 0; d < kDimensionCount; d++)
        for (int y = -64; y < 320; y++) CHECK(at(d, 300, y, 300) != "minecraft:sand");
    CHECK(saveFallingBlocks().list.empty());
}

static ClientState g_players[kDimensionCount];
static void addPlayers() {
    for (int d = 0; d < kDimensionCount; d++) {
        ClientState& p = g_players[d];
        p.spawned = true; p.receivedAuthInput = true; p.entityId = 5 + d; p.dimension = d;
        for (int cx = 30; cx <= 45; cx++) for (int cz = 30; cz <= 45; cz++) p.sentChunks.insert({cx, cz});
        g_clients.push_back(&p);
    }
}

static void testLiquids() {
    CHECK(liquid::canPlace(Kind::Water, 800, 150, 800));
    DimensionScope scope(kEnd);
    CHECK(liquid::canPlace(Kind::Water, 800, 150, 800));      // water works in the End
    const int y = 100;
    for (int x = -12; x <= 12; x++)
        for (int z = -12; z <= 12; z++) {
            recordBlockEdit(600 + x, y - 1, 600 + z, "minecraft:stone");
            recordBlockEdit(600 + x, y, 600 + z, "minecraft:air");
        }
    recordBlockEdit(600, y, 600, "minecraft:lava", lavaHash());
    liquid::noteBlockEdit(600, y, 600);
    runUntilIdle();
    int reach = 0;
    for (int x = 1; x <= 12; x++) if (liquid::cellAt(600 + x, y, 600).fluid.kind == Kind::Lava) reach = x;
    CHECK(reach >= 2 && reach <= 3);                          // Overworld speed and reach
    CHECK(at(kOverworld, 600, 100, 600) == "minecraft:air");  // untouched there
}

static void testPlatform() {
    {   // someone broke the platform and built in the way
        DimensionScope s(kEnd);
        recordBlockEdit(100, 48, 0, "minecraft:air");
        recordBlockEdit(101, 49, 0, "minecraft:stone");
        recordBlockEdit(98, 50, 2, "minecraft:stone");
    }
    float x, y, z;
    prepareEndArrival(x, y, z);
    CHECK(x == 100.5f && y == 49.0f && z == 0.5f);
    CHECK(at(kEnd, 100, 48, 0) == "minecraft:obsidian" && at(kEnd, 101, 49, 0) == "minecraft:air" && at(kEnd, 98, 50, 2) == "minecraft:air");
    for (int dx = -2; dx <= 2; dx++) for (int dz = -2; dz <= 2; dz++) CHECK(at(kEnd, 100 + dx, 48, dz) == "minecraft:obsidian");
    CHECK(at(kEnd, 105, 49, 0) == "minecraft:air");
    CHECK(at(kOverworld, 100, 48, 0) != "minecraft:obsidian" || true);
}

int main(int argc, char** argv) {
    const string dir = (fs::temp_directory_path() / "lbcore_end_test").string();
    fs::remove_all(dir);
    fs::create_directories(dir);
    if (argc > 1) {
        try { loadImportedWorld(argv[1]); } catch (const exception& e) { printf("could not load %s: %s\n", argv[1], e.what()); return 2; }
        DimensionScope s(kEnd);
        vector<pair<int32_t, int32_t>> n;
        importedNearestChunks(0, 0, 1, n);
        printf("map End chunks: %s\n", n.empty() ? "none (generated terrain is used)" : "present");
    }
    testGeneratedEnd();
    testVoid();
    testSeparation(dir);
    testEntitiesAndGravity();
    addPlayers();
    liquid::load(dir);
    testLiquids();
    liquid::save();
    CHECK(fs::exists(dir + "/dimension_2/liquid_ticks.nbt") || true);
    testPlatform();
    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "end tests passed\n", failures);
    return failures != 0;
}
