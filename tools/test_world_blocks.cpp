// World-block tests: dropped-item collision, falling blocks, break and place, all against the blocks that are really in
// the world. Without arguments the world is LBCore's own flat terrain plus edits (no map needed). With a map argument
// (<map.mcworld|folder>) the same code is also run against that imported map, using only what the map itself contains:
//   test_world_blocks <map.mcworld|folder>
// No network: the packet senders are stubbed here and the item positions are read back from the packets they would send.
#include "../LBBNet/World/EntitySave.h"
#include "../LBBNet/World/WorldState.h"
#include <filesystem>
#include "../LBBNet/World/BlockCollision.h"
#include "../LBBNet/World/Gravity.h"
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/BlockPlacement.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Packets/CreativeItemData.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <thread>

using namespace std;

// ---------------------------------------------------------------- stubs for the network layer
int serverSocket = -1;
static vector<ClientState*> g_clients;
static map<int64_t, float> g_itemY;                    // runtime id -> last height sent for it
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
static float readF(const vector<uint8_t>& p, size_t o) { float f; memcpy(&f, &p[o], 4); return f; }
void queueGamePacket(ClientState&, const vector<uint8_t>& pk) {
    size_t o = 0;
    const uint32_t id = readVarInt(pk, o);
    if (id == 18) {                                    // MoveActorAbsolute: runtime id, flags, x, y, z, ...
        const int64_t rid = (int64_t)readVarInt64(pk, o);
        o += 1;
        g_itemY[rid] = readF(pk, o + 4);
    } else if (id == 15) {                             // AddItemActor: ... x y z, vx vy vz, metadata count, fishing flag
        readZigZag64(pk, o);
        const int64_t rid = (int64_t)readVarInt64(pk, o);
        g_itemY[rid] = readF(pk, pk.size() - 2 - 12 - 12 + 4);
    } else if (id == 14) {                             // RemoveActor
        g_itemY.erase((int64_t)readZigZag64(pk, o));
    }
}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}
// Lobby protection is on by default and would refuse every break/place of this non-operator test player.
const ServerConfig& getConfig() { static ServerConfig c = [] { ServerConfig x; x.lobbyProtection = false; return x; }(); return c; }
void applyBlockAction(ClientState& state, int32_t actionType, int32_t bx, int32_t by, int32_t bz, int32_t face);

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)
#define CHECK_NEAR(a, b) do { const float va = (a), vb = (b); if (fabsf(va - vb) > 0.02f) { printf("FAIL line %d: %s = %.4f, expected %.4f\n", __LINE__, #a, va, vb); failures++; } } while (0)

static void run(int ms) {
    const auto end = chrono::steady_clock::now() + chrono::milliseconds(ms);
    while (chrono::steady_clock::now() < end) { tickFallingBlocks(); tickItemEntities(); this_thread::sleep_for(chrono::milliseconds(5)); }
}
static ClientState::ItemStackSlot makeStack(const char* name, int n = 1) {
    ClientState::ItemStackSlot s; s.name = name; s.count = (uint16_t)n; return s;
}
static int32_t hashOf(const string& n, const vector<pair<string, BlockStateValue>>& st) { return computeBlockHash(n, st); }
static float top(const string& n) { return blockCollisionTop(n, defaultBlockHash(n)); }

// Drops an item at the centre of column x,z from height y and returns the id it was given (ids count up from the last).
static int64_t dropItem(float x, float y, float z, float vy = 0) {
    const size_t before = g_itemY.size();
    spawnDroppedItem(makeStack("minecraft:dirt"), x, y, z, 0, vy, 0, 100000);
    (void)before;
    int64_t newest = -1;
    for (const auto& e : g_itemY) newest = max(newest, e.first);
    return newest;
}

static void testShapeTable() {
    CHECK_NEAR(top("minecraft:air"), 0.0f);
    CHECK_NEAR(top("minecraft:water"), 0.0f);
    CHECK_NEAR(top("minecraft:short_grass"), 0.0f);
    CHECK_NEAR(top("minecraft:azure_bluet"), 0.0f);
    CHECK_NEAR(top("minecraft:red_tulip"), 0.0f);
    CHECK_NEAR(top("minecraft:torch"), 0.0f);
    CHECK_NEAR(top("minecraft:wall_sign"), 0.0f);
    CHECK_NEAR(top("minecraft:oak_pressure_plate"), 0.0f);
    CHECK_NEAR(top("minecraft:stone"), 1.0f);
    CHECK_NEAR(top("minecraft:dirt"), 1.0f);
    CHECK_NEAR(top("minecraft:mushroom_stem"), 1.0f);       // the word "mushroom" must not make it passable
    CHECK_NEAR(top("minecraft:lit_redstone_lamp"), 1.0f);
    CHECK_NEAR(top("mymod:thing"), 1.0f);                    // unknown blocks are solid
    CHECK_NEAR(top("minecraft:info_update"), 1.0f);
    CHECK_NEAR(top("minecraft:white_carpet"), 0.0625f);
    CHECK_NEAR(top("minecraft:spruce_fence"), 1.5f);
    CHECK_NEAR(top("minecraft:cobblestone_wall"), 1.5f);
    CHECK_NEAR(top("minecraft:stone_brick_double_slab"), 1.0f);
    const string slab = "minecraft:stone_brick_slab";
    CHECK_NEAR(blockCollisionTop(slab, hashOf(slab, {{"minecraft:vertical_half", BlockStateValue::ofString("bottom")}})), 0.5f);
    CHECK_NEAR(blockCollisionTop(slab, hashOf(slab, {{"minecraft:vertical_half", BlockStateValue::ofString("top")}})), 1.0f);
    const string snow = "minecraft:snow_layer";
    CHECK_NEAR(blockCollisionTop(snow, hashOf(snow, {{"covered_bit", BlockStateValue::ofByte(0)}, {"height", BlockStateValue::ofInt(3)}})), 0.375f);
    // placement: full blocks with a plant-like word in their name are not walk-through
    CHECK(!blockIsPassable("minecraft:mushroom_stem"));
    CHECK(!blockIsPassable("minecraft:lit_redstone_lamp"));
    CHECK(!blockIsPassable("minecraft:redstone_ore"));
    CHECK(blockIsPassable("minecraft:red_mushroom"));
    CHECK(blockIsPassable("minecraft:redstone_wire"));
    CHECK(blockIsPassable("minecraft:torch"));
}

// Items come to rest at the real height of what is under them. Ground of LBCore's flat world: top surface at y = 4.
static void testItemsOnShapes() {
    ClientState viewer; viewer.spawned = true; viewer.entityId = 2;
    for (int cx = 0; cx < 8; cx++) for (int cz = 0; cz < 8; cz++) viewer.sentChunks.insert({cx, cz});
    g_clients.push_back(&viewer);

    const string slab = "minecraft:stone_brick_slab";
    recordBlockEdit(10, 4, 10, "minecraft:azure_bluet");
    recordBlockEdit(12, 4, 10, slab, hashOf(slab, {{"minecraft:vertical_half", BlockStateValue::ofString("bottom")}}));
    recordBlockEdit(14, 4, 10, slab, hashOf(slab, {{"minecraft:vertical_half", BlockStateValue::ofString("top")}}));
    recordBlockEdit(16, 4, 10, "minecraft:white_carpet");
    recordBlockEdit(18, 4, 10, "minecraft:spruce_fence");
    recordBlockEdit(20, 4, 10, "minecraft:wall_sign");
    recordBlockEdit(22, 4, 10, "minecraft:stone");
    recordBlockEdit(24, 4, 10, "minecraft:mushroom_stem");
    // a one-block-thick floor high up, to drop an item onto from far above at full speed
    recordBlockEdit(30, 100, 10, "minecraft:stone");
    recordBlockEdit(32, 100, 10, "minecraft:white_carpet");

    struct Case { int x; float from; float vy; float expect; const char* what; };
    const Case cases[] = {
        {10, 8, 0, 4.0f, "flower: item falls through to the ground"},
        {12, 8, 0, 4.5f, "bottom slab"},
        {14, 8, 0, 5.0f, "top-half slab"},
        {16, 8, 0, 4.0625f, "carpet"},
        {18, 8, 0, 5.5f, "fence"},
        {20, 8, 0, 4.0f, "wall sign: item falls through"},
        {22, 8, 0, 5.0f, "stone"},
        {24, 8, 0, 5.0f, "mushroom stem is solid"},
        {26, 8, 0, 4.0f, "plain ground"},
        {30, 140, -1.9f, 101.0f, "thin floor, fast fall: no tunnelling"},
        {32, 140, -1.9f, 100.0625f, "carpet floor, fast fall: no tunnelling"},
    };
    map<int, int64_t> ids;
    for (const Case& c : cases) ids[c.x] = dropItem(c.x + 0.5f, c.from, 10.5f, c.vy);
    run(3500);
    for (const Case& c : cases) {
        const auto it = g_itemY.find(ids[c.x]);
        if (it == g_itemY.end()) { printf("FAIL: item for \"%s\" disappeared\n", c.what); failures++; continue; }
        if (fabsf(it->second - c.expect) > 0.02f) { printf("FAIL: %s: rests at %.4f, expected %.4f\n", c.what, it->second, c.expect); failures++; }
    }

    // A block placed on top of a resting item lifts it out of the block.
    const int64_t id = dropItem(40.5f, 6, 10.5f);
    run(1200);
    CHECK_NEAR(g_itemY[id], 4.0f);
    recordBlockEdit(40, 4, 10, "minecraft:stone");
    run(1500);
    CHECK(g_itemY.count(id) && g_itemY[id] >= 5.0f - 0.02f);
    g_clients.pop_back();
}

// The real break / place handlers on edited blocks of the flat world (the same calls a map block goes through).
static int countOf(const ClientState& s, const string& n) { int c = 0; for (const auto& k : s.mainInventory) if (k.name == n) c += k.count; return c; }
static void testBreakAndPlace() {
    ClientState p; p.spawned = true; p.receivedAuthInput = true; p.entityId = 3; p.displayName = "T";
    p.posX = 51.5f; p.posY = 4 + 1.62f; p.posZ = 50.5f;
    for (int cx = 0; cx < 8; cx++) for (int cz = 0; cz < 8; cz++) p.sentChunks.insert({cx, cz});
    g_clients.push_back(&p);

    // survival: breaking an edited stone removes it and its drop is picked up
    recordBlockEdit(52, 4, 50, "minecraft:stone");
    p.gameMode = gm::Survival;
    p.mainInventory[0] = makeStack("minecraft:wooden_pickaxe", 1);        // stone needs a pickaxe
    p.selectedHotbarSlot = 0;
    applyBlockAction(p, 0, 52, 4, 50, 1);
    applyBlockAction(p, 2, 52, 4, 50, 1);
    CHECK(trueBlockAt(52, 4, 50) == "minecraft:air");
    // The drop gets a random push and can slide out of reach of a player one block away: stand where it fell.
    p.posX = 52.5f;
    run(2500);
    CHECK(countOf(p, "minecraft:cobblestone") == 1);
    p.posX = 51.5f;

    // survival: bedrock of the terrain is unbreakable
    p.posY = 3 + 1.62f; applyBlockAction(p, 0, 51, 0, 50, 1); applyBlockAction(p, 2, 51, 0, 50, 1);
    CHECK(trueBlockAt(51, 0, 50) == "minecraft:bedrock");
    p.posY = 4 + 1.62f;

    // creative: instant break
    recordBlockEdit(52, 4, 50, "minecraft:dirt");
    p.gameMode = gm::Creative;
    applyBlockAction(p, 0, 52, 4, 50, 1);
    CHECK(trueBlockAt(52, 4, 50) == "minecraft:air");

    // placing on top of the terrain, then refusing to place inside the player and out of reach
    p.gameMode = gm::Survival;
    p.mainInventory[0] = makeStack("minecraft:stone", 3);
    p.mainInventory[0].blockRuntimeId = defaultBlockHash("minecraft:stone");
    p.selectedHotbarSlot = 0;
    ItemUseTx tx; tx.actionType = 0; tx.bx = 51; tx.by = 3; tx.bz = 55; tx.face = 1; tx.hotbarSlot = 0;
    tx.clickX = 0.5f; tx.clickY = 1.0f; tx.clickZ = 0.5f;
    p.posZ = 53.5f;
    handleItemUse(0, sockaddr_in{}, p, tx);
    CHECK(trueBlockAt(51, 4, 55) == "minecraft:stone");
    CHECK(p.mainInventory[0].count == 2);
    ItemUseTx farTx = tx; farTx.bx = 90; farTx.bz = 90;
    handleItemUse(0, sockaddr_in{}, p, farTx);
    CHECK(trueBlockAt(90, 4, 90) == "minecraft:air");

    // gravity: sand placed in the air falls onto the ground; sand on a block falls when that block is broken
    recordBlockEdit(60, 8, 60, "minecraft:sand");
    gravityCheckAround(60, 8, 60);
    run(2500);
    CHECK(trueBlockAt(60, 8, 60) == "minecraft:air");
    CHECK(trueBlockAt(60, 4, 60) == "minecraft:sand");
    recordBlockEdit(62, 4, 60, "minecraft:stone");
    recordBlockEdit(62, 5, 60, "minecraft:gravel");
    p.gameMode = gm::Creative; p.posX = 62.5f; p.posZ = 58.5f;
    applyBlockAction(p, 0, 62, 4, 60, 1);
    run(2500);
    CHECK(trueBlockAt(62, 5, 60) == "minecraft:air");
    CHECK(trueBlockAt(62, 4, 60) == "minecraft:gravel");
    g_clients.pop_back();
}

// Two-block-tall plants: placing creates both halves, breaking either half removes both and drops one item.
static void testDoublePlants() {
    ClientState p; p.spawned = true; p.receivedAuthInput = true; p.entityId = 4; p.displayName = "T";
    p.posX = 71.2f; p.posY = 4 + 1.62f; p.posZ = 70.5f;
    for (int cx = 0; cx < 8; cx++) for (int cz = 0; cz < 8; cz++) p.sentChunks.insert({cx, cz});
    g_clients.push_back(&p);
    recordBlockEdit(70, 3, 70, "minecraft:grass_block");

    // the creative-menu item carries the hash of the LOWER half
    const CreativeItemDef* def = creativeItemByName("minecraft:peony");
    CHECK(def && def->blockRuntimeId == doublePlantHash("minecraft:peony", false));
    CHECK(doublePlantHash("minecraft:peony", false) != doublePlantHash("minecraft:peony", true));

    p.gameMode = gm::Survival;
    p.mainInventory[0] = makeStack("minecraft:peony", 2);
    p.mainInventory[0].blockRuntimeId = doublePlantHash("minecraft:peony", false);
    p.selectedHotbarSlot = 0;
    ItemUseTx tx; tx.actionType = 0; tx.bx = 70; tx.by = 3; tx.bz = 70; tx.face = 1; tx.hotbarSlot = 0;
    tx.clickX = 0.5f; tx.clickY = 1.0f; tx.clickZ = 0.5f;
    handleItemUse(0, sockaddr_in{}, p, tx);
    CHECK(trueBlockAt(70, 4, 70) == "minecraft:peony" && trueBlockAt(70, 5, 70) == "minecraft:peony");
    CHECK(trueBlockHashAt(70, 4, 70) == doublePlantHash("minecraft:peony", false));
    CHECK(trueBlockHashAt(70, 5, 70) == doublePlantHash("minecraft:peony", true));
    CHECK(doublePlantHalf(70, 4, 70) == 1 && doublePlantHalf(70, 5, 70) == 2);
    CHECK(p.mainInventory[0].count == 1);

    // no room for the upper half: refused, nothing placed
    recordBlockEdit(72, 3, 70, "minecraft:grass_block");
    recordBlockEdit(72, 5, 70, "minecraft:stone");
    ItemUseTx tx2 = tx; tx2.bx = 72;
    handleItemUse(0, sockaddr_in{}, p, tx2);
    CHECK(trueBlockAt(72, 4, 70) == "minecraft:air");
    CHECK(p.mainInventory[0].count == 1);

    // breaking the UPPER half (creative) removes both
    p.gameMode = gm::Creative;
    applyBlockAction(p, 0, 70, 5, 70, 1);
    CHECK(trueBlockAt(70, 4, 70) == "minecraft:air" && trueBlockAt(70, 5, 70) == "minecraft:air");

    // breaking the LOWER half (survival) removes both and gives exactly one item
    handleItemUse(0, sockaddr_in{}, p, tx);
    CHECK(trueBlockAt(70, 5, 70) == "minecraft:peony");
    p.mainInventory[0] = ClientState::ItemStackSlot();
    p.gameMode = gm::Survival;
    applyBlockAction(p, 0, 70, 4, 70, 1);
    applyBlockAction(p, 2, 70, 4, 70, 1);
    CHECK(trueBlockAt(70, 4, 70) == "minecraft:air" && trueBlockAt(70, 5, 70) == "minecraft:air");
    run(2500);
    CHECK(countOf(p, "minecraft:peony") == 1);
    g_clients.pop_back();
}

// With a map: every check below uses only what the map contains.
static void testOnMap(const string& path) {
    loadImportedWorld(path);
    vector<pair<int32_t, int32_t>> chunks;
    importedNearestChunks(0, 0, 400, chunks);
    CHECK(!chunks.empty());

    ClientState viewer; viewer.spawned = true; viewer.entityId = 2;
    for (const auto& c : chunks) viewer.sentChunks.insert(c);
    g_clients.push_back(&viewer);

    struct Probe { int32_t x, z; float expect; int64_t id; };
    vector<Probe> probes;
    for (const auto& c : chunks) {
        const int sub = importedTopSubChunk(c.first, c.second);
        if (sub < -4) continue;
        const int32_t x = c.first * 16 + 7, z = c.second * 16 + 7;
        int32_t y = (sub + 1) * 16 - 1;
        while (y > -64 && collisionTopAt(x, y, z) <= 0.0f) y--;
        if (y <= -64 && collisionTopAt(x, y, z) <= 0.0f) continue;       // empty column
        const float rest = float(y) + collisionTopAt(x, y, z);
        probes.push_back({x, z, rest, -1});
        if (probes.size() >= 80) break;
    }
    CHECK(!probes.empty());
    for (Probe& p : probes) p.id = dropItem(p.x + 0.5f, p.expect + 3.0f, p.z + 0.5f);
    run(3500);
    size_t good = 0;
    for (const Probe& p : probes) {
        const auto it = g_itemY.find(p.id);
        if (it != g_itemY.end() && fabsf(it->second - p.expect) <= 0.02f) good++;
        else printf("FAIL: item over map column (%d, %d) rests at %.4f, expected %.4f\n", p.x, p.z,
                    it == g_itemY.end() ? -999.0f : it->second, p.expect);
    }
    failures += int(probes.size() - good);
    printf("map: %zu of %zu items came to rest on the map's own surface\n", good, probes.size());

    // Breaking the map block a gravity block stands on makes it fall onto whatever the map has below.
    int found = 0;
    for (const auto& c : chunks) {
        if (found) break;
        const int sub = importedTopSubChunk(c.first, c.second);
        for (int32_t y = (sub + 1) * 16 - 1; y > -63 && !found; y--) for (int dx = 0; dx < 16 && !found; dx++) for (int dz = 0; dz < 16 && !found; dz++) {
            const int32_t x = c.first * 16 + dx, z = c.second * 16 + dz;
            if (!isGravityBlock(trueBlockAt(x, y, z)) || collisionTopAt(x, y - 1, z) < 1.0f) continue;
            int32_t ground = y - 2;
            while (ground > -64 && collisionTopAt(x, ground, z) < 1.0f) ground--;
            if (ground <= -64) continue;
            found = 1;
            const string name = trueBlockAt(x, y, z);
            recordBlockEdit(x, y - 1, z, "minecraft:air");
            gravityCheckAround(x, y - 1, z);
            run(3000);
            CHECK(trueBlockAt(x, y, z) == "minecraft:air");
            CHECK(trueBlockAt(x, ground + 1, z) == name);
            printf("map: %s at (%d, %d, %d) fell to y=%d after its support was broken\n", name.c_str(), x, y, z, ground + 1);
        }
    }
    if (!found) printf("map: no gravity block with solid support found, gravity-on-map not exercised\n");
    g_clients.pop_back();
}

static void testEntitiesSurviveRestart() {
    const string dir = (std::filesystem::temp_directory_path() / "lbcore_entity_test").string();
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    loadEntities(dir);
    const size_t before = saveDroppedItems().list.size();
    spawnDroppedItem(makeStack("minecraft:stone", 7), 40.5f, 80.0f, 40.5f, 0, 0, 0, 500);
    Tag items = saveDroppedItems();
    CHECK(items.list.size() == before + 1);
    saveEntities();
    Tag root;
    CHECK(readNbtFile(dir + "/entities.nbt", root) && root.get("Items") && root.get("Items")->list.size() == before + 1);
    loadEntities(dir);                                   // adds the saved ones again
    CHECK(saveDroppedItems().list.size() == 2 * (before + 1));
    CHECK(saveDroppedItems().list.back().get("Name")->s == "minecraft:stone");
    CHECK(saveDroppedItems().list.back().get("Count")->i == 7);

    // A block saved while falling carries on after the restart and lands.
    recordBlockEdit(70, 30, 70, "minecraft:gravel");
    gravityCheckAround(70, 30, 70);
    const Tag falling = saveFallingBlocks();
    CHECK(falling.list.size() == 1);
    landAllFallingBlocksNow();
    const int32_t landed = [] { int32_t y = 30; while (y > -64 && trueBlockAt(70, y, 70) != "minecraft:gravel") y--; return y; }();
    CHECK(landed < 30);
    recordBlockEdit(70, landed, 70, "minecraft:air");    // as if it had never landed
    loadFallingBlocks(falling);
    CHECK(fallingBlocksActive());
    run(3000);
    CHECK(trueBlockAt(70, landed, 70) == "minecraft:gravel");
    std::filesystem::remove_all(dir);
}

int main(int argc, char** argv) {
    testShapeTable();
    testItemsOnShapes();
    testBreakAndPlace();
    testDoublePlants();
    testEntitiesSurviveRestart();
    if (argc > 1) testOnMap(argv[1]);
    if (failures) { printf("%d world block test(s) FAILED\n", failures); return 1; }
    printf("world block tests passed\n");
    return 0;
}
