// Liquid tests: flow, falling, drying up, infinite water, obsidian / cobblestone / stone, washing away, waterlogging,
// buckets (survival and creative inventory, lobby protection), per-tick budget, unloaded chunks, persistence.
// Runs on LBCore's own flat terrain (no map needed). With a map argument it also checks that the map's own liquids stay
// still until a block next to them changes:  test_liquids <map.mcworld|folder>
// No network: the packet senders are stubbed and the block updates are read back from the packets they would send.
#include "../LBBNet/World/EntitySave.h"
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/Liquids.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/World/WorldState.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <thread>

using namespace std;
using liquid::Kind;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static int g_layer1Packets = 0, g_layer0Packets = 0;
static int32_t g_lastLayer1Hash = -1;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>& pk) {
    size_t o = 0;
    if (readVarInt(pk, o) != 21) return;                    // UpdateBlock
    readZigZag32(pk, o); readZigZag32(pk, o); readZigZag32(pk, o);
    const int32_t hash = (int32_t)readVarInt(pk, o);
    readVarInt(pk, o);
    if (readVarInt(pk, o) == 1) { g_layer1Packets++; g_lastLayer1Hash = hash; } else g_layer0Packets++;
}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}
static ServerConfig g_cfg;
const ServerConfig& getConfig() { return g_cfg; }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static int32_t waterHash(int d = 0) { return computeBlockHash("minecraft:water", {{"liquid_depth", BlockStateValue::ofInt(d)}}); }
static int32_t lavaHash(int d = 0) { return computeBlockHash("minecraft:lava", {{"liquid_depth", BlockStateValue::ofInt(d)}}); }
static void putWater(int x, int y, int z) { recordBlockEdit(x, y, z, "minecraft:water", waterHash()); }
static void putLava(int x, int y, int z) { recordBlockEdit(x, y, z, "minecraft:lava", lavaHash()); }
static int amountAt(int x, int y, int z) { return liquid::cellAt(x, y, z).fluid.amount; }
static Kind kindAt(int x, int y, int z) { return liquid::cellAt(x, y, z).fluid.kind; }
static bool isAir(int x, int y, int z) { return trueBlockAt(x, y, z) == "minecraft:air"; }

// Runs the simulation in real time until nothing is queued (or the limit passes).
static void settle(int maxMs = 15000) {
    const auto end = chrono::steady_clock::now() + chrono::milliseconds(maxMs);
    int idle = 0;
    while (chrono::steady_clock::now() < end) {
        liquid::tick();
        tickItemEntities();
        this_thread::sleep_for(chrono::milliseconds(4));
        if (!liquid::busy()) { if (++idle > 20) break; } else idle = 0;
    }
}
static void runFor(int ms) {
    const auto end = chrono::steady_clock::now() + chrono::milliseconds(ms);
    while (chrono::steady_clock::now() < end) { liquid::tick(); this_thread::sleep_for(chrono::milliseconds(4)); }
}
static ClientState::ItemStackSlot makeStack(const char* name, int n = 1) {
    ClientState::ItemStackSlot s; s.name = name; s.count = (uint16_t)n; return s;
}
static int countOf(const ClientState& s, const string& n) { int c = 0; for (const auto& k : s.mainInventory) if (k.name == n) c += k.count; return c; }
static ClientState* newPlayer(ClientState& p, float x, float z) {
    p.spawned = true; p.receivedAuthInput = true; p.entityId = 5; p.displayName = "T";
    p.posX = x; p.posY = 4 + 1.62f; p.posZ = z; p.gameMode = gm::Survival;
    for (int cx = -2; cx < 48; cx++) for (int cz = -2; cz < 48; cz++) p.sentChunks.insert({cx, cz});
    g_clients.push_back(&p);
    return &p;
}
static void useBucket(ClientState& p, int x, int y, int z, int face) {
    ItemUseTx tx;
    p.posX = x + 0.5f; p.posZ = z + 2.5f; p.posY = 4 + 1.62f;
    tx.actionType = 0; tx.bx = x; tx.by = y; tx.bz = z; tx.face = face; tx.hotbarSlot = 0;
    handleItemUse(-1, sockaddr_in{}, p, tx);
}

static void testSetup() {
    CHECK(trueBlockAt(20, 3, 20) != "minecraft:air");
    CHECK(isAir(20, 4, 20));
    CHECK(liquid::cellAt(20, 4, 20).hold);
    CHECK(kindAt(20, 4, 20) == Kind::None);
}

static void testWaterSpreadsAndDries() {
    putWater(20, 4, 20);
    settle();
    for (int k = 1; k <= 7; k++) { CHECK(kindAt(20 + k, 4, 20) == Kind::Water); CHECK(amountAt(20 + k, 4, 20) == 8 - k); CHECK(trueBlockAt(20 + k, 4, 20) == "minecraft:flowing_water"); }
    CHECK(isAir(28, 4, 20));
    CHECK(kindAt(20, 5, 20) == Kind::None);                 // nothing climbs
    CHECK(liquid::cellAt(20, 4, 20).fluid.source());
    recordBlockEdit(20, 4, 20, "minecraft:air");            // source removed: the flow dries up
    settle();
    for (int k = 0; k <= 8; k++) CHECK(isAir(20 + k, 4, 20));
    for (int dz = -8; dz <= 8; dz++) CHECK(isAir(20, 4, 20 + dz));
}

static void testLava() {
    putLava(40, 4, 20);
    settle(20000);
    CHECK(amountAt(41, 4, 20) == 6); CHECK(amountAt(42, 4, 20) == 4); CHECK(amountAt(43, 4, 20) == 2);
    CHECK(kindAt(44, 4, 20) == Kind::None);
    CHECK(trueBlockAt(41, 4, 20) == "minecraft:flowing_lava");
    recordBlockEdit(40, 4, 20, "minecraft:air");
    settle(20000);
    for (int k = 0; k <= 4; k++) CHECK(isAir(40 + k, 4, 20));
}

static void testFalling() {
    // a ledge: water at the edge flows off it, falls to the ground and spreads there
    recordBlockEdit(60, 8, 20, "minecraft:stone");
    putWater(60, 9, 20);
    settle();
    CHECK(amountAt(61, 9, 20) == 7);
    CHECK(kindAt(62, 9, 20) == Kind::None);                 // a cell that can fall does not also spread sideways
    for (int y = 8; y >= 4; y--) CHECK(kindAt(61, y, 20) == Kind::Water && liquid::cellAt(61, y, 20).fluid.falling);
    CHECK(amountAt(62, 4, 20) == 7); CHECK(amountAt(63, 4, 20) == 6);
    CHECK(kindAt(60, 4, 20) == Kind::Water);                // under the ledge
    recordBlockEdit(60, 9, 20, "minecraft:air");
    settle();
    for (int y = 4; y <= 10; y++) for (int dx = -8; dx <= 8; dx++) CHECK(isAir(61 + dx, y, 20) || (y == 8 && dx == -1));
    recordBlockEdit(60, 8, 20, "minecraft:air");
    // a column of falling water above the ground when the source itself floats in the air
    putWater(80, 12, 40);
    settle();
    for (int y = 11; y >= 4; y--) CHECK(kindAt(80, y, 40) == Kind::Water);
    // (left in place: a free-floating source feeds a plus-shaped cluster of falling columns that thins out slowly)
}

static void testInfinite() {
    putWater(80, 4, 20); putWater(82, 4, 20);
    settle();
    CHECK(liquid::cellAt(81, 4, 20).fluid.source());
    recordBlockEdit(80, 4, 20, "minecraft:air"); recordBlockEdit(82, 4, 20, "minecraft:air");
    settle();
    // lava never becomes infinite
    putLava(100, 4, 20); putLava(102, 4, 20);
    settle(25000);
    CHECK(!liquid::cellAt(101, 4, 20).fluid.source());
    recordBlockEdit(100, 4, 20, "minecraft:air"); recordBlockEdit(102, 4, 20, "minecraft:air");
    settle(25000);
}

static void testMixing() {
    putWater(120, 4, 20); putLava(121, 4, 20);              // lava source touched by water: obsidian
    settle();
    CHECK(trueBlockAt(121, 4, 20) == "minecraft:obsidian");
    // flowing lava met by water: cobblestone
    putLava(140, 4, 20);
    settle(20000);
    CHECK(kindAt(142, 4, 20) == Kind::Lava);
    putWater(144, 4, 20);
    settle(20000);
    bool cobble = false;
    for (int x = 141; x <= 143; x++) if (trueBlockAt(x, 4, 20) == "minecraft:cobblestone") cobble = true;
    CHECK(cobble);
    // lava falling onto water: stone
    putWater(160, 4, 20); putLava(160, 8, 20);
    settle(20000);
    CHECK(trueBlockAt(160, 4, 20) == "minecraft:stone");
}

static void testWashAway() {
    recordBlockEdit(180, 4, 20, "minecraft:torch");
    recordBlockEdit(182, 4, 20, "minecraft:short_grass");
    recordBlockEdit(184, 4, 20, "minecraft:stone");         // stays
    putWater(179, 4, 20);
    const size_t itemsBefore = saveDroppedItems().list.size();
    settle();
    CHECK(trueBlockAt(180, 4, 20) == "minecraft:flowing_water");
    CHECK(trueBlockAt(182, 4, 20) == "minecraft:flowing_water");
    CHECK(trueBlockAt(184, 4, 20) == "minecraft:stone");
    bool torch = false;
    for (const Tag& t : saveDroppedItems().list) if (t.get("Name") && t.get("Name")->s.find("torch") != string::npos) torch = true;
    CHECK(torch);
    printf("wash: %zu new dropped item(s)\n", saveDroppedItems().list.size() - itemsBefore);
    recordBlockEdit(179, 4, 20, "minecraft:air");
    settle();
    // lava burns plants without drops
    recordBlockEdit(200, 4, 20, "minecraft:torch");
    const size_t items2 = saveDroppedItems().list.size();
    putLava(199, 4, 20);
    settle(20000);
    CHECK(trueBlockAt(200, 4, 20) == "minecraft:flowing_lava");
    CHECK(saveDroppedItems().list.size() == items2);
}

static void testWaterlogging(ClientState& p) {
    g_cfg.lobbyProtection = false;
    recordBlockEdit(220, 4, 20, "minecraft:stone_block_slab");
    p.posX = 220.5f; p.posZ = 22.5f;
    p.gameMode = gm::Survival;
    p.mainInventory[0] = makeStack("minecraft:water_bucket");
    g_layer1Packets = 0;
    useBucket(p, 220, 4, 20, 1);
    int32_t h = 0;
    CHECK(liquid::layer1Override(220, 4, 20, h) && h == waterHash());
    CHECK(trueBlockAt(220, 4, 20) == "minecraft:stone_block_slab");
    CHECK(g_layer1Packets >= 1 && g_lastLayer1Hash == waterHash());
    CHECK(p.mainInventory[0].name == "minecraft:bucket" && p.mainInventory[0].count == 1);
    settle();
    CHECK(isAir(221, 4, 20));                               // waterlogged water does not flow out
    CHECK(liquid::cellAt(220, 4, 20).fluid.source() && liquid::cellAt(220, 4, 20).inLayer1);
    // a neighbouring flow does not move it either; breaking the block leaves a water source
    recordBlockEdit(220, 4, 20, "minecraft:air");
    settle();
    CHECK(trueBlockAt(220, 4, 20) == "minecraft:water");
    CHECK(liquid::cellAt(220, 4, 20).fluid.source() && !liquid::cellAt(220, 4, 20).inLayer1);
    CHECK(liquid::layer1Override(220, 4, 20, h) && h == defaultBlockHash("minecraft:air"));
    recordBlockEdit(220, 4, 20, "minecraft:air");
    settle();
    // placing a waterloggable block into a source waterlogs it
    putWater(240, 4, 20);
    recordBlockEdit(240, 4, 20, "minecraft:oak_stairs");
    CHECK(liquid::cellAt(240, 4, 20).inLayer1);
    // an empty bucket takes the water out of the block again, the block stays
    p.mainInventory[0] = makeStack("minecraft:bucket");
    useBucket(p, 240, 4, 20, 1);
    CHECK(!liquid::cellAt(240, 4, 20).inLayer1);
    CHECK(trueBlockAt(240, 4, 20) == "minecraft:oak_stairs");
    CHECK(p.mainInventory[0].name == "minecraft:water_bucket");
    CHECK(!liquid::isWaterloggable("minecraft:chest") && liquid::isWaterloggable("minecraft:oak_trapdoor"));
}

static void testBuckets(ClientState& p) {
    g_cfg.lobbyProtection = false;
    p.mainInventory = {};
    // survival, stack of empty buckets: one becomes a water bucket in another slot
    putWater(260, 4, 20);
    p.mainInventory[0] = makeStack("minecraft:bucket", 3);
    p.posX = 260.5f; p.posZ = 22.5f;
    useBucket(p, 260, 4, 20, 1);
    CHECK(isAir(260, 4, 20));
    CHECK(countOf(p, "minecraft:bucket") == 2 && countOf(p, "minecraft:water_bucket") == 1);
    // pouring from a held water bucket: block placed on the face side, bucket becomes empty
    p.mainInventory = {};
    p.mainInventory[0] = makeStack("minecraft:water_bucket");
    useBucket(p, 260, 3, 20, 1);                             // top face of the ground block
    CHECK(trueBlockAt(260, 4, 20) == "minecraft:water" && liquid::cellAt(260, 4, 20).fluid.source());
    CHECK(p.mainInventory[0].name == "minecraft:bucket" && p.mainInventory[0].count == 1);
    // water bucket onto a source of its own kind: nothing happens, bucket stays full
    p.mainInventory[0] = makeStack("minecraft:water_bucket");
    useBucket(p, 260, 4, 20, 1);
    CHECK(p.mainInventory[0].name == "minecraft:water_bucket");
    // single empty bucket in hand scoops lava
    p.mainInventory[0] = makeStack("minecraft:bucket");
    recordBlockEdit(260, 4, 20, "minecraft:air");
    settle(20000);
    putLava(262, 4, 20);
    useBucket(p, 262, 4, 20, 1);
    CHECK(isAir(262, 4, 20) && p.mainInventory[0].name == "minecraft:lava_bucket" && p.mainInventory[0].count == 1);
    // scooping a flowing cell does nothing
    putWater(264, 4, 20);
    settle();
    p.mainInventory[0] = makeStack("minecraft:bucket");
    useBucket(p, 265, 4, 20, 1);
    CHECK(p.mainInventory[0].name == "minecraft:bucket" && kindAt(265, 4, 20) == Kind::Water);
    recordBlockEdit(264, 4, 20, "minecraft:air");
    settle();
    // full inventory: the extra filled bucket is dropped, not lost
    for (auto& s : p.mainInventory) s = makeStack("minecraft:cobblestone", 64);
    p.mainInventory[0] = makeStack("minecraft:bucket", 2);
    putWater(266, 4, 20);
    const size_t items = saveDroppedItems().list.size();
    useBucket(p, 266, 4, 20, 1);
    CHECK(p.mainInventory[0].count == 1 && saveDroppedItems().list.size() == items + 1);
    recordBlockEdit(266, 4, 20, "minecraft:air");
    // creative: the full bucket stays after pouring
    p.mainInventory = {};
    p.gameMode = gm::Creative;
    p.mainInventory[0] = makeStack("minecraft:water_bucket");
    useBucket(p, 268, 3, 20, 1);
    CHECK(trueBlockAt(268, 4, 20) == "minecraft:water" && p.mainInventory[0].name == "minecraft:water_bucket");
    p.mainInventory[0] = makeStack("minecraft:bucket", 1);
    putLava(270, 4, 20);
    useBucket(p, 270, 4, 20, 1);
    CHECK(isAir(270, 4, 20) && p.mainInventory[0].name == "minecraft:bucket" && countOf(p, "minecraft:lava_bucket") == 1);
    recordBlockEdit(268, 4, 20, "minecraft:air");
    settle();
    // lobby protection: a player who is not an operator cannot scoop or pour
    p.gameMode = gm::Survival; p.isOperator = false; g_cfg.lobbyProtection = true;
    p.mainInventory = {};
    putWater(280, 4, 20);
    p.mainInventory[0] = makeStack("minecraft:bucket");
    useBucket(p, 280, 4, 20, 1);
    CHECK(liquid::cellAt(280, 4, 20).fluid.source() && p.mainInventory[0].name == "minecraft:bucket");
    p.mainInventory[0] = makeStack("minecraft:water_bucket");
    useBucket(p, 290, 3, 20, 1);
    CHECK(isAir(290, 4, 20) && p.mainInventory[0].name == "minecraft:water_bucket");
    p.isOperator = true;
    useBucket(p, 290, 3, 20, 1);
    CHECK(trueBlockAt(290, 4, 20) == "minecraft:water");
    p.isOperator = false; g_cfg.lobbyProtection = false;
    settle();
}

static void testBudgetAndLoading(ClientState& p) {
    g_cfg.liquidUpdatesPerTick = 3;
    liquid::resetStats();
    for (int i = 0; i < 12; i++) putWater(300 + i * 20, 4, 40);
    settle(30000);
    CHECK(liquid::maxFlowUpdatesPerTick() > 0 && liquid::maxFlowUpdatesPerTick() <= 3);
    for (int i = 0; i < 12; i++) CHECK(amountAt(300 + i * 20 + 7, 4, 40) == 1);       // still finishes, only slower
    printf("budget: at most %zu flow updates in one tick (limit 3)\n", liquid::maxFlowUpdatesPerTick());
    g_cfg.liquidUpdatesPerTick = 32;
    for (int i = 0; i < 12; i++) recordBlockEdit(300 + i * 20, 4, 40, "minecraft:air");
    settle(30000);

    // unloaded chunk: nothing moves until a player has the chunk
    ClientState farClient; farClient.spawned = true; farClient.entityId = 9;
    const auto saved = p.sentChunks;
    p.sentChunks.clear();
    g_clients.push_back(&farClient);
    putWater(500, 4, 500);
    runFor(600);
    CHECK(isAir(501, 4, 500));
    farClient.sentChunks.insert({500 >> 4, 500 >> 4});
    farClient.sentChunks.insert({(500 >> 4) + 1, 500 >> 4});
    farClient.sentChunks.insert({(500 >> 4) - 1, 500 >> 4});
    runFor(2500);                                           // parked work is looked at once a second
    settle(8000);
    CHECK(amountAt(501, 4, 500) == 7);
    g_clients.pop_back();
    p.sentChunks = saved;
    recordBlockEdit(500, 4, 500, "minecraft:air");
    settle();
}

static void testPersistence(ClientState& p) {
    const string dir = (std::filesystem::temp_directory_path() / "lbcore_liquid_test").string();
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    liquid::load(dir);
    recordBlockEdit(600, 4, 20, "minecraft:stone_block_slab");
    p.mainInventory = {}; p.mainInventory[0] = makeStack("minecraft:water_bucket"); p.gameMode = gm::Survival;
    useBucket(p, 600, 4, 20, 1);
    CHECK(liquid::cellAt(600, 4, 20).inLayer1);
    putWater(620, 4, 20);
    runFor(120);                                            // a couple of ticks, flow not finished
    CHECK(liquid::pendingUpdates() > 0);
    liquid::save();
    CHECK(std::filesystem::exists(dir + "/liquid_layer1.bin"));
    CHECK(std::filesystem::exists(dir + "/liquid_ticks.nbt"));
    liquid::clearPending();
    liquid::load(dir);                                       // "restart": layer-1 file and pending flow come back
    int32_t h = 0;
    CHECK(liquid::layer1Override(600, 4, 20, h) && h == waterHash());
    CHECK(liquid::pendingUpdates() > 0);
    settle();
    CHECK(amountAt(627, 4, 20) == 1);
    // a damaged tick file is ignored
    { FILE* f = fopen((dir + "/liquid_ticks.nbt").c_str(), "wb"); fputs("garbage", f); fclose(f); }
    liquid::load(dir);
    CHECK(liquid::layer1Override(600, 4, 20, h));
    std::filesystem::remove_all(dir);
    recordBlockEdit(620, 4, 20, "minecraft:air");
    settle();
}

// Imported map: its own liquids do not move until a block next to them changes.
static void testOnMap(const string& path) {
    loadImportedWorld(path);
    vector<pair<int32_t, int32_t>> chunks;
    importedNearestChunks(0, 0, 150, chunks);
    ClientState v; v.spawned = true; v.entityId = 20;
    for (const auto& c : chunks) v.sentChunks.insert(c);
    g_clients.push_back(&v);
    struct Found { int x, y, z, sx, sz; };
    vector<Found> sources;
    size_t liquids = 0;
    for (const auto& c : chunks) {
        const int top = importedTopSubChunk(c.first, c.second);
        if (top < -4) continue;
        for (int y = (top + 1) * 16 - 1; y >= -64; y--) for (int dx = 0; dx < 16; dx++) for (int dz = 0; dz < 16; dz++) {
            const int x = c.first * 16 + dx, z = c.second * 16 + dz;
            const liquid::Cell cell = liquid::cellAt(x, y, z);
            if (cell.fluid.kind == Kind::None) continue;
            liquids++;
            if (!cell.fluid.source() || cell.inLayer1 || sources.size() >= 3) continue;
            static const int ox[4] = {1, -1, 0, 0}, oz[4] = {0, 0, 1, -1};
            for (int i = 0; i < 4; i++) {
                const string n = trueBlockAt(x + ox[i], y, z + oz[i]);
                const liquid::Cell w = liquid::cellAt(x + ox[i], y, z + oz[i]);
                if (!w.hold && !liquid::isWaterloggable(n) && w.fluid.kind == Kind::None && !n.empty()){
                    sources.push_back({x, y, z, x + ox[i], z + oz[i]});
                    break;
                }
            }
        }
        if (sources.size() >= 3) break;
    }
    printf("map: %zu liquid cell(s) in the nearest chunks, %zu source(s) with a solid side wall\n", liquids, sources.size());
    string before;
    runFor(1200);
    CHECK(liquid::pendingUpdates() == 0);                    // nothing is scanned or queued by itself
    for (const Found& f : sources) {
        const string n = trueBlockAt(f.sx, f.y, f.sz);
        CHECK(kindAt(f.sx, f.y, f.sz) == Kind::None);
        recordBlockEdit(f.sx, f.y, f.sz, "minecraft:air");  // a block next to the liquid changes: now it flows
        settle(25000);
        const Kind k = kindAt(f.sx, f.y, f.sz);
        printf("map: source at (%d, %d, %d), wall %s broken -> %s\n", f.x, f.y, f.z, n.c_str(), trueBlockAt(f.sx, f.y, f.sz).c_str());
        CHECK(k != Kind::None || trueBlockAt(f.sx, f.y, f.sz) != "minecraft:air");
    }
    if (sources.empty()) {
        printf("map: no liquid source with a wall found; pouring water on the map's own surface instead\n");
        for (const auto& c : chunks) {
            const int top = importedTopSubChunk(c.first, c.second);
            if (top < -4) continue;
            const int x = c.first * 16 + 8, z = c.second * 16 + 8;
            int y = (top + 1) * 16 - 1;
            while (y > -63 && trueBlockAt(x, y, z) == "minecraft:air") y--;
            if (y <= -63 || y > 300 || !liquid::cellAt(x, y + 1, z).hold) continue;
            const string ground = trueBlockAt(x, y, z);
            if (liquid::cellAt(x, y, z).hold) continue;
            putWater(x, y + 1, z);
            settle(25000);
            printf("map: water poured on %s at (%d, %d, %d): neighbour is %s\n", ground.c_str(), x, y + 1, z, trueBlockAt(x + 1, y + 1, z).c_str());
            CHECK(trueBlockAt(x, y, z) == ground);
            CHECK(kindAt(x + 1, y + 1, z) == Kind::Water || kindAt(x + 1, y, z) == Kind::Water || trueBlockAt(x + 1, y + 1, z) != "minecraft:air");
            recordBlockEdit(x, y + 1, z, "minecraft:air");
            settle(25000);
            break;
        }
    }
    g_clients.pop_back();
}

int main(int argc, char** argv) {
    g_cfg.lobbyProtection = false;
    const string dir = (std::filesystem::temp_directory_path() / "lbcore_liquid_state").string();
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    liquid::load(dir);
    ClientState p;
    newPlayer(p, 50.5f, 50.5f);
    testSetup();
    testWaterSpreadsAndDries();
    testLava();
    testFalling();
    testInfinite();
    testMixing();
    testWashAway();
    testWaterlogging(p);
    testBuckets(p);
    testBudgetAndLoading(p);
    testPersistence(p);
    if (argc > 1) testOnMap(argv[1]);
    std::filesystem::remove_all(dir);
    if (failures) { printf("%d liquid test(s) FAILED\n", failures); return 1; }
    printf("liquid tests passed\n");
    return 0;
}
