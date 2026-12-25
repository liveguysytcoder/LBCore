// Cartography table and maps: whole requests built byte by byte, storage, rendering, packets and using an empty map.
// No network: packets are stubbed and recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemStackRequestPacket.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Server/Crafting.h"
#include "../LBBNet/Server/ItemRules.h"
#include "../LBBNet/Server/MapNet.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace std;
typedef ClientState::ItemStackSlot Slot;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static vector<pair<ClientState*, vector<uint8_t>>> g_sent;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState& to, const vector<uint8_t>& p) { g_sent.push_back({&to, p}); }
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static const string kDir = "test_cartography_state";

static Slot stk(const string& name, int count = 1) {
    Slot s;
    ResolvedItem ri;
    if (!resolveItemName(name, 0, ri)) { printf("unknown item %s\n", name.c_str()); failures++; return s; }
    s.name = ri.name; s.aux = ri.aux; s.blockRuntimeId = ri.blockRuntimeId; s.count = uint16_t(count); s.stackNetworkId = 1;
    return s;
}
static ClientState& fresh() {
    static ClientState p;
    p = ClientState();
    p.spawned = true; p.displayName = "T"; p.gameMode = gm::Survival;
    p.posX = 1000.5f; p.posY = 120.0f; p.posZ = 1000.5f;
    g_clients.assign(1, &p);
    g_sent.clear();
    return p;
}
static void slotInfo(vector<uint8_t>& b, uint8_t container, uint8_t slot, int32_t netId) {
    writeUByte(b, container); writeBool(b, false); writeUByte(b, slot);
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(uint32_t(netId) >> (8 * i)));
}
static vector<uint8_t> request(const function<void(vector<uint8_t>&, int&)>& actions) {
    vector<uint8_t> body; int n = 0;
    actions(body, n);
    vector<uint8_t> p = {0x93, 0x01};
    writeVarInt(p, 1);
    writeZigZag32(p, -2);
    writeVarInt(p, uint32_t(n));
    p.insert(p.end(), body.begin(), body.end());
    writeVarInt(p, 0);
    for (int i = 0; i < 4; i++) p.push_back(0xff);
    return p;
}
static void actCraft(vector<uint8_t>& b, int& n) { writeVarInt(b, 10); writeUByte(b, 12); writeVarInt(b, 800001); writeUByte(b, 1); n++; }
static void actOptional(vector<uint8_t>& b, int& n) { writeVarInt(b, 13); writeUByte(b, 15); writeVarInt(b, 800001); writeInt(b, -1); n++; }
static void actConsume(vector<uint8_t>& b, int& n, int count, uint8_t c, uint8_t sl) { writeVarInt(b, 5); writeUByte(b, 5); writeUByte(b, uint8_t(count)); slotInfo(b, c, sl, 1); n++; }
static void actTake(vector<uint8_t>& b, int& n, int count, uint8_t dc = 59, uint8_t ds = 0) {
    writeVarInt(b, 0); writeUByte(b, 0); writeUByte(b, uint8_t(count)); slotInfo(b, 60, 50, 1); slotInfo(b, dc, ds, 0); n++;
}
static void run(ClientState& p, const vector<uint8_t>& pkt) { handleItemStackRequest(-1, sockaddr_in{}, p, pkt, 2); }
static bool lastOk() {
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it) if (it->second.size() > 3 && it->second[0] == 0x94 && it->second[1] == 0x01) return it->second[3] == 0;
    return false;
}
static int mapPackets() { int n = 0; for (const auto& m : g_sent) if (!m.second.empty() && m.second[0] == 67) n++; return n; }
static int invCount(const ClientState& p, const char* name) { int n = 0; for (const Slot& s : p.mainInventory) if (s.name == name) n += s.count; return n; }
static void finishRendering() { for (int i = 0; i < 2000; i++) maps::tick(); }
static void openTable(ClientState& p) {
    recordBlockEdit(1001, 119, 1000, "minecraft:cartography_table");
    crafting::openStation(-1, sockaddr_in{}, p, crafting::kStationCartography, 1001, 119, 1000);
}
static Slot newMap(int scale = 0) {
    maps::MapSpec spec;
    spec.id = maps::reserveId();
    spec.scale = scale;
    maps::centreFor(1000.5, 1000.5, scale, spec.centerX, spec.centerZ);
    maps::add(spec);
    Slot s = stk("minecraft:filled_map");
    maps::setId(s, spec.id);
    return s;
}
// Puts A and B in the table, crafts, consumes like the client does and takes the result to the cursor.
static void craft(ClientState& p, const Slot& a, const Slot& b, int take = 1, bool optional = false) {
    p.cursorItem = Slot();
    p.stationSlot[0] = a; p.stationSlot[1] = b;
    run(p, request([&](vector<uint8_t>& v, int& n) {
        if (optional) actOptional(v, n); else actCraft(v, n);
        if (a.count) actConsume(v, n, 1, 55, 12);
        if (b.count) actConsume(v, n, 1, 56, 13);
        actTake(v, n, take);
    }));
}

static void testScreenAndRecipes() {
    ClientState& p = fresh();
    CHECK(crafting::stationForBlock("minecraft:cartography_table") == crafting::kStationCartography);
    openTable(p);
    bool opened = false;                                      // ContainerOpen (46), window 12, type 30
    for (const auto& m : g_sent) if (m.second.size() > 2 && m.second[0] == 46 && m.second[1] == 12 && m.second[2] == 30) opened = true;
    CHECK(opened);

    // zoom: new id, scale + 1, one map and one paper used; the client's Consume takes nothing more
    const Slot map0 = newMap();
    const int64_t id0 = maps::idOf(map0);
    g_sent.clear();
    craft(p, map0, stk("minecraft:paper", 3));
    const int64_t id1 = maps::idOf(p.cursorItem);
    CHECK(lastOk() && id1 > id0 && maps::find(id1) && maps::find(id1)->scale == 1);
    CHECK(p.stationSlot[0].count == 0 && p.stationSlot[1].count == 2);
    CHECK(maps::find(id1)->centerX == maps::find(id0)->centerX && maps::find(id1)->centerZ == maps::find(id0)->centerZ);
    finishRendering();
    CHECK(mapPackets() >= 1 && maps::find(id1)->rendered);

    // clone, through CraftRecipeOptional as well: two maps with the same id and NBT
    craft(p, map0, stk("minecraft:empty_map", 2), 2, true);
    CHECK(lastOk() && p.cursorItem.count == 2 && maps::idOf(p.cursorItem) == id0 && p.cursorItem.nbt == map0.nbt);
    CHECK(p.stationSlot[0].count == 0 && p.stationSlot[1].count == 1);

    // lock, then no zoom
    craft(p, map0, stk("minecraft:glass_pane", 2));
    CHECK(lastOk() && maps::idOf(p.cursorItem) == id0 && maps::find(id0)->locked && itemrules::nbtInt(p.cursorItem.nbt, "map_is_locked") == 1);
    CHECK(p.stationSlot[1].count == 1);
    const Slot lockedMap = p.cursorItem;
    craft(p, lockedMap, stk("minecraft:paper"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    craft(p, lockedMap, stk("minecraft:glass_pane"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1);

    // scale 4, wrong items and an unknown map: refused, nothing consumed
    craft(p, newMap(4), stk("minecraft:paper"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    craft(p, newMap(), stk("minecraft:stick"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    craft(p, stk("minecraft:stick"), stk("minecraft:paper"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    Slot ghost = stk("minecraft:filled_map");
    maps::setId(ghost, 999999);
    craft(p, ghost, stk("minecraft:paper"));
    CHECK(!lastOk() && p.stationSlot[0].count == 1);
    craft(p, stk("minecraft:paper"), stk("minecraft:compass"));
    CHECK(!lastOk() && p.stationSlot[1].count == 1);

    // paper alone becomes an empty map
    craft(p, stk("minecraft:paper"), Slot());
    CHECK(lastOk() && p.cursorItem.name == "minecraft:empty_map");

    // an uncollected result is never overwritten
    p.cursorItem = Slot();
    p.stationSlot[0] = newMap(); p.stationSlot[1] = stk("minecraft:empty_map", 2);
    run(p, request([](vector<uint8_t>& v, int& n) { actCraft(v, n); }));
    const int64_t waiting = maps::idOf(p.pendingCreatedOutput);
    CHECK(lastOk() && waiting);
    p.stationSlot[0] = newMap();
    run(p, request([](vector<uint8_t>& v, int& n) { actCraft(v, n); }));
    CHECK(!lastOk() && maps::idOf(p.pendingCreatedOutput) == waiting && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);

    // closing gives the inputs and the result back
    crafting::returnItems(p, false);
    CHECK(invCount(p, "minecraft:filled_map") == 3 && invCount(p, "minecraft:empty_map") == 1 && p.craftStation == 0);

    // all or nothing: a later action fails, so no item, lock or new map stays behind
    ClientState& t = fresh();
    openTable(t);
    const Slot m2 = newMap();
    t.stationSlot[0] = m2; t.stationSlot[1] = stk("minecraft:glass_pane");
    run(t, request([](vector<uint8_t>& v, int& n) { actCraft(v, n); actConsume(v, n, 1, 29, 7); }));     // empty inventory slot
    CHECK(!lastOk() && t.stationSlot[0].count == 1 && t.stationSlot[1].count == 1 && !maps::find(maps::idOf(m2))->locked);
    CHECK(t.pendingCreatedOutput.count == 0);

    // creative uses up the items the same way
    ClientState& c = fresh();
    c.gameMode = gm::Creative;
    openTable(c);
    craft(c, newMap(), stk("minecraft:paper", 2));
    CHECK(lastOk() && c.stationSlot[0].count == 0 && c.stationSlot[1].count == 1);
}

static void testStorage() {
    maps::load(kDir);
    const Slot a = newMap(2);
    finishRendering();
    const int64_t id = maps::idOf(a);
    const auto before = maps::find(id)->colors;
    maps::lock(id);
    maps::load(kDir);                                          // a restart
    const maps::MapInfo* m = maps::find(id);
    CHECK(m && m->scale == 2 && m->locked && m->rendered && m->colors == before);
    CHECK(maps::reserveId() > id);

    // damaged files are skipped, and their ids are not used again
    { ofstream f(kDir + "/maps/map_5000.nbt", ios::binary); f << "not nbt"; }
    { ofstream f(kDir + "/maps/map_junk.nbt", ios::binary); f << "x"; }
    { ofstream f(kDir + "/maps/next_id.txt"); f << "garbage"; }
    maps::load(kDir);
    CHECK(maps::find(5000) == nullptr && maps::find(id) != nullptr);
    CHECK(maps::reserveId() > 5000);

    int32_t x, z;
    maps::centreFor(0, 0, 0, x, z);       CHECK(x == 0 && z == 0);
    maps::centreFor(64, -65, 0, x, z);    CHECK(x == 128 && z == -128);
    maps::centreFor(1000.5, 0, 1, x, z);  CHECK(x == 1088 && z == 64);
}

static uint8_t pixel(const maps::MapInfo& m, int32_t x, int32_t z) {
    return m.colors[size_t(z - (m.centerZ - 64)) * 128 + size_t(x - (m.centerX - 64))];
}

static void testRenderAndPackets() {
    ClientState& p = fresh();
    // a synthetic picture on the superflat ground (grass at y=3): a pond and a stone pillar
    const Slot a = newMap();
    const int64_t id = maps::idOf(a);
    const maps::MapInfo* m = maps::find(id);
    recordBlockEdit(1000, 3, 1000, "minecraft:water");
    recordBlockEdit(1002, 10, 1000, "minecraft:stone");
    maps::handleMapInfoRequest(-1, sockaddr_in{}, p, [&] { vector<uint8_t> v; writeZigZag64(v, id); return v; }(), 0);
    CHECK(mapPackets() == 0);                                  // still rendering: sent when done
    CHECK(maps::renderStep(16, 100000).empty());               // at most 16 rows a step
    finishRendering();
    CHECK(mapPackets() == 1 && m->rendered);
    CHECK(pixel(*m, 1000, 1000) / 4 == 12 && pixel(*m, 1002, 1000) / 4 == 11 && pixel(*m, 1004, 1000) / 4 == 1);
    CHECK((pixel(*m, 1002, 1000) & 3) == 2 && (pixel(*m, 1002, 1001) & 3) == 0);     // higher than north / lower than north

    // the packet, read back
    vector<uint8_t> b;
    for (const auto& s : g_sent) if (s.second[0] == 67) b = s.second;
    size_t o = 0;
    CHECK(readVarInt(b, o) == 67 && readZigZag64(b, o) == id && readVarInt(b, o) == (maps::kFlagInit | maps::kFlagTexture));
    CHECK(readUByte(b, o) == 0 && !readBool(b, o));
    CHECK(readZigZag32(b, o) == m->centerX && readVarInt(b, o) == 0 && readZigZag32(b, o) == m->centerZ);
    CHECK(readVarInt(b, o) == 1 && readZigZag64(b, o) == id && readUByte(b, o) == 0);
    CHECK(readZigZag32(b, o) == 128 && readZigZag32(b, o) == 128 && readZigZag32(b, o) == 0 && readZigZag32(b, o) == 0);
    CHECK(readVarInt(b, o) == 16384);
    for (int i = 0; i < 16384; i++) if (readVarInt(b, o) != maps::rgba(m->colors[size_t(i)])) { CHECK(false); break; }
    CHECK(o == b.size());

    // bad requests never throw and send nothing
    g_sent.clear();
    maps::handleMapInfoRequest(-1, sockaddr_in{}, p, {}, 0);
    maps::handleMapInfoRequest(-1, sockaddr_in{}, p, {0xff, 0xff}, 0);
    maps::handleMapInfoRequest(-1, sockaddr_in{}, p, {0x7e}, 0);
    CHECK(mapPackets() == 0);
}

static void useAir(ClientState& p) {
    ItemUseTx tx{};
    tx.actionType = 1;
    tx.hotbarSlot = 0;
    handleItemUse(-1, sockaddr_in{}, p, tx);
}

static void testEmptyMap() {
    ClientState& p = fresh();
    p.mainInventory[0] = stk("minecraft:empty_map");
    useAir(p);
    const int64_t first = maps::idOf(p.mainInventory[0]);
    CHECK(first && invCount(p, "minecraft:empty_map") == 0 && invCount(p, "minecraft:filled_map") == 1);
    CHECK(itemrules::nbtInt(p.mainInventory[0].nbt, "map_name_index") == int(first));
    useAir(p);                                                 // now holding a filled map: nothing new
    CHECK(maps::idOf(p.mainInventory[0]) == first && maps::find(first + 1) == nullptr);

    p.mainInventory[0] = stk("minecraft:empty_map", 3);
    p.mainInventory[1] = Slot();
    useAir(p);
    CHECK(p.mainInventory[0].count == 2 && maps::idOf(p.mainInventory[1]) == first + 1);

    for (Slot& s : p.mainInventory) s = stk("minecraft:stick");
    p.mainInventory[0] = stk("minecraft:empty_map", 2);        // no room: nothing is used up and no id is spent
    useAir(p);
    CHECK(p.mainInventory[0].count == 2 && maps::find(first + 2) == nullptr);

    ClientState& c = fresh();
    c.gameMode = gm::Creative;
    c.mainInventory[0] = stk("minecraft:empty_map");
    useAir(c);
    CHECK(invCount(c, "minecraft:empty_map") == 1 && invCount(c, "minecraft:filled_map") == 1);

    ClientState& s = fresh();
    s.gameMode = gm::Spectator;
    s.mainInventory[0] = stk("minecraft:empty_map");
    useAir(s);
    CHECK(invCount(s, "minecraft:empty_map") == 1 && invCount(s, "minecraft:filled_map") == 0);
    finishRendering();
}

int main() {
    getConfig();
    filesystem::remove_all(kDir);
    maps::load(kDir);
    testScreenAndRecipes();
    testStorage();
    testRenderAndPackets();
    testEmptyMap();
    filesystem::remove_all(kDir);
    if (failures) { printf("%d cartography test(s) FAILED\n", failures); return 1; }
    printf("cartography tests passed\n");
    return 0;
}
