// Brewing stands: the potion graph, the tick, saving and loading, breaking, the screen's item rules (whole
// ItemStackRequests built byte by byte) and the potion mixes in CraftingData. No network: packets are recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/CraftingDataPacket.h"
#include "../LBBNet/Packets/CreativeItemData.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/ItemStackRequestPacket.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Server/Brewing.h"
#include "../LBBNet/Server/BrewingUI.h"
#include "../LBBNet/Server/Furnace.h"
#include "../LBBNet/Server/Potions.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/World/WorldState.h"
#include "../LBNet/Server/Clients.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>

using namespace std;
namespace fs = std::filesystem;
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

constexpr int kX = 3000, kY = 101, kZ = 3000;
constexpr uint8_t ING = 9, BOT = 10, FUEL = 11, INV = 29, CUR = 59;

static Slot item(const char* name, int count = 1, uint32_t aux = 0) {
    Slot s;
    s.name = string("minecraft:") + name; s.count = uint16_t(count); s.aux = aux; s.stackNetworkId = 1;
    if (!itemIdForName(s.name)) { printf("unknown item %s\n", name); failures++; }
    return s;
}
static bool is(const Slot& s, const char* name, int count, uint32_t aux = 0) {
    return s.name == string("minecraft:") + name && s.count == count && s.aux == aux;
}
static int dropped() { return int(saveDroppedItems().list.size()); }

static ClientState g_p[2];
static ClientState& player(int i = 0) {
    ClientState& p = g_p[i];
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.entityId = 2 + i; p.displayName = "P" + to_string(i);
    p.gameMode = gm::Survival; p.xuid = "10" + to_string(i);
    p.posX = kX + 0.5f; p.posY = kY + 1.62f; p.posZ = kZ - 1.5f;
    return p;
}
static void placeStand(int x = kX) { recordBlockEdit(x, kY, kZ, "minecraft:brewing_stand", brewing::blockHash(false, false, false)); }
static brewing::State& newStand() {
    brewing::forgetAll();
    recordBlockEdit(kX, kY, kZ, "minecraft:air");
    placeStand();
    g_sent.clear();
    return *brewing::stateAt(kOverworld, kX, kY, kZ);
}
static ClientState& openStand(int i = 0) {
    ClientState& p = player(i);
    if (i == 0) g_clients.assign(1, &p); else g_clients.push_back(&p);
    CHECK(brewing::open(-1, sockaddr_in{}, p, kX, kY, kZ));
    return p;
}

// ---------------------------------------------------------------- requests, byte by byte
static void slotInfo(vector<uint8_t>& b, uint8_t container, uint8_t slot, int32_t netId) {
    writeUByte(b, container); writeBool(b, false); writeUByte(b, slot);
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(uint32_t(netId) >> (8 * i)));
}
static void actPlace(vector<uint8_t>& b, int& n, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    writeVarInt(b, 1); writeUByte(b, 1); writeUByte(b, uint8_t(count)); slotInfo(b, sc, ss, 1); slotInfo(b, dc, ds, 0); n++;
}
static void actSwap(vector<uint8_t>& b, int& n, uint8_t ac, uint8_t as, uint8_t bc, uint8_t bs) {
    writeVarInt(b, 2); writeUByte(b, 2); slotInfo(b, ac, as, 1); slotInfo(b, bc, bs, 1); n++;
}
static void actDrop(vector<uint8_t>& b, int& n, int count, uint8_t c, uint8_t s) {
    writeVarInt(b, 3); writeUByte(b, 3); writeUByte(b, uint8_t(count)); slotInfo(b, c, s, 1); writeBool(b, false); n++;
}
static bool send(ClientState& p, const function<void(vector<uint8_t>&, int&)>& actions) {
    vector<uint8_t> body; int n = 0;
    actions(body, n);
    vector<uint8_t> pkt = {0x93, 0x01};
    writeVarInt(pkt, 1); writeZigZag32(pkt, 7); writeVarInt(pkt, uint32_t(n));
    pkt.insert(pkt.end(), body.begin(), body.end());
    writeVarInt(pkt, 0);
    for (int i = 0; i < 4; i++) pkt.push_back(0xff);
    g_sent.clear();
    handleItemStackRequest(-1, sockaddr_in{}, p, pkt, 2);
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it)
        if (it->second.size() > 3 && it->second[0] == 0x94 && it->second[1] == 0x01) return it->second[3] == 0;
    return false;
}
static bool move(ClientState& p, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    return send(p, [&](vector<uint8_t>& b, int& n) { actPlace(b, n, count, sc, ss, dc, ds); });
}

// ---------------------------------------------------------------- the potion graph
static void testRecipes() {
    auto out = [](const char* ing, uint32_t aux, const char* bottle = "minecraft:potion") {
        string name; uint32_t a = 0;
        return potions::brew(string("minecraft:") + ing, bottle, aux, name, a) ? int(a) : -1;
    };
    CHECK(out("nether_wart", 0) == 4);
    CHECK(out("golden_carrot", 4) == 5 && out("redstone", 5) == 6 && out("fermented_spider_eye", 6) == 8);
    CHECK(out("sugar", 4) == 14 && out("redstone", 14) == 15 && out("glowstone_dust", 14) == 16);
    CHECK(out("glowstone_dust", 17) == 42 && out("glowstone_dust", 15) == -1 && out("redstone", 16) == -1);
    CHECK(out("turtle_helmet", 4) == 37 && out("phantom_membrane", 4) == 40 && out("redstone", 40) == 41);
    CHECK(out("fermented_spider_eye", 0) == 34 && out("sugar", 0) == 1 && out("sugar", 1) == -1);
    CHECK(out("nether_wart", 4) == -1 && out("nether_wart", 0, "minecraft:glass_bottle") == -1);
    string name; uint32_t aux = 0;
    CHECK(potions::brew("minecraft:gunpowder", "minecraft:potion", 22, name, aux) && name == "minecraft:splash_potion" && aux == 22);
    CHECK(potions::brew("minecraft:dragon_breath", "minecraft:splash_potion", 22, name, aux) && name == "minecraft:lingering_potion" && aux == 22);
    CHECK(!potions::brew("minecraft:dragon_breath", "minecraft:potion", 22, name, aux));

    // every item of the table exists, every data value is one the creative menu has, and every effect can be reached
    set<uint32_t> creative;
    for (uint32_t id = 1; id < 6000; id++)
        if (const CreativeItemDef* d = creativeItemByNetId(id)) if (string(d->name) == "minecraft:potion") creative.insert(d->aux);
    set<uint32_t> reached = {0};
    for (bool grew = true; grew;) {
        grew = false;
        for (const potions::Mix& m : potions::mixes()) if (reached.count(m.from) && reached.insert(m.to).second) grew = true;
    }
    for (const potions::Mix& m : potions::mixes()) CHECK(itemIdForName(m.reagent) != 0 && creative.count(m.to));
    for (uint32_t a : creative) if (a != 36) CHECK(reached.count(a));       // 36 (decay) cannot be brewed
    CHECK(!reached.count(36));
}

// ---------------------------------------------------------------- the tick
static void testTick() {
    brewing::State s;
    s.slot[0] = item("nether_wart", 2);
    s.slot[1] = item("potion"); s.slot[2] = item("potion"); s.slot[3] = item("glass_bottle");
    brewing::tickState(s);
    CHECK(s.brewTime == 0 && s.fuel == 0);                                   // no fuel
    s.slot[4] = item("blaze_powder", 2);
    brewing::tickState(s);
    CHECK(s.fuel == 19 && s.fuelTotal == 20 && s.brewTime == 400 && s.slot[4].count == 1);
    for (int i = 0; i < 399; i++) brewing::tickState(s);
    CHECK(s.brewTime == 1 && is(s.slot[1], "potion", 1, 0));
    brewing::tickState(s);
    CHECK(s.brewTime == 0 && is(s.slot[1], "potion", 1, 4) && is(s.slot[2], "potion", 1, 4));
    CHECK(is(s.slot[3], "glass_bottle", 1) && s.slot[0].count == 1);
    brewing::tickState(s);
    CHECK(s.brewTime == 0 && s.fuel == 19);                                  // nothing left to do: no charge used

    // taking the ingredient away cancels
    s.slot[1] = item("potion");
    brewing::tickState(s);
    CHECK(s.brewTime == 400 && s.fuel == 18);
    s.slot[0] = Slot();
    brewing::tickState(s);
    CHECK(s.brewTime == 0 && is(s.slot[1], "potion", 1, 0));
    // changing it cancels, and the new one starts on the next tick
    s.slot[0] = item("nether_wart");
    brewing::tickState(s);
    s.slot[0] = item("gunpowder");
    brewing::tickState(s);
    CHECK(s.brewTime == 0);
    brewing::tickState(s);
    CHECK(s.brewTime == 400 && s.fuel == 16);

    // one blaze powder is exactly 20 brews
    brewing::State t;
    t.slot[4] = item("blaze_powder");
    int brews = 0;
    for (int i = 0; i < 25; i++) {
        t.slot[0] = item("nether_wart"); t.slot[1] = item("potion");
        for (int k = 0; k < 401; k++) brewing::tickState(t);
        brews += t.slot[1].aux == 4;
    }
    CHECK(brews == 20 && t.fuel == 0);

    // dragon breath leaves a bottle
    brewing::State d;
    d.slot[0] = item("dragon_breath"); d.slot[1] = item("splash_potion", 1, 5); d.slot[4] = item("blaze_powder");
    for (int k = 0; k < 401; k++) brewing::tickState(d);
    CHECK(is(d.slot[1], "lingering_potion", 1, 5) && is(d.slot[0], "glass_bottle", 1) && d.spilledBottles == 0);
}

// ---------------------------------------------------------------- the screen
static void testScreen() {
    brewing::State& st = newStand();
    ClientState& p = openStand();
    bool opened = false;
    for (auto& m : g_sent) if (m.second.size() > 2 && m.second[0] == 46 && m.second[1] == brewing::kWindowId) opened = m.second[2] == 4;
    CHECK(opened);
    p.mainInventory[0] = item("nether_wart", 10);
    p.mainInventory[1] = item("potion");
    p.mainInventory[2] = item("blaze_powder", 3);
    p.mainInventory[3] = item("glass_bottle", 8);
    p.mainInventory[4] = item("stick", 4);

    // only valid items in each slot
    CHECK(!move(p, 4, INV, 4, ING, 0));
    CHECK(!move(p, 4, INV, 4, BOT, 1));
    CHECK(!move(p, 4, INV, 4, FUEL, 4));
    CHECK(!move(p, 1, INV, 1, ING, 0));
    CHECK(!move(p, 1, INV, 1, FUEL, 4));
    CHECK(!move(p, 1, INV, 0, BOT, 1));
    CHECK(!move(p, 1, INV, 1, BOT, 0));                     // not a bottle slot number
    CHECK(!move(p, 1, INV, 1, BOT, 4));
    CHECK(!send(p, [](vector<uint8_t>& b, int& n) { actSwap(b, n, BOT, 2, INV, 3); }));    // 8 bottles into one slot
    CHECK(!send(p, [](vector<uint8_t>& b, int& n) { actSwap(b, n, ING, 0, INV, 4); }));
    CHECK(st.slot[0].count == 0 && st.slot[1].count == 0 && st.slot[4].count == 0 && is(p.mainInventory[3], "glass_bottle", 8));

    CHECK(move(p, 10, INV, 0, ING, 0) && is(st.slot[0], "nether_wart", 10));
    CHECK(move(p, 1, INV, 1, BOT, 2) && is(st.slot[2], "potion", 1));
    CHECK(move(p, 8, INV, 3, BOT, 1) && is(st.slot[1], "glass_bottle", 1) && p.mainInventory[3].count == 7);   // clamped to one
    CHECK(!move(p, 1, INV, 3, BOT, 1));                     // full
    CHECK(move(p, 3, INV, 2, FUEL, 4) && st.slot[4].count == 3);

    // a failed action undoes the ones before it and skips the ones after it
    const int before = dropped();
    CHECK(!send(p, [](vector<uint8_t>& b, int& n) {
        actPlace(b, n, 5, ING, 0, CUR, 0);
        actDrop(b, n, 1, FUEL, 4);
        actPlace(b, n, 1, INV, 4, BOT, 3);                  // a stick: refused
        actPlace(b, n, 1, BOT, 2, INV, 8);
    }));
    CHECK(st.slot[0].count == 10 && p.cursorItem.count == 0 && st.slot[4].count == 3 && dropped() == before);
    CHECK(is(st.slot[2], "potion", 1) && p.mainInventory[8].count == 0);

    // a request that turns out to be malformed half way changes nothing either
    send(p, [](vector<uint8_t>& b, int& n) {
        actPlace(b, n, 5, ING, 0, CUR, 0);
        writeVarInt(b, 1); writeUByte(b, 1); n++;           // cut off
    });
    CHECK(st.slot[0].count == 10 && p.cursorItem.count == 0 && dropped() == before);

    // the server brews; the other viewer sees it and gets the data values
    ClientState& other = openStand(1);
    g_sent.clear();
    brewing::tick();
    bool fuelSent = false, brewSent = false;
    for (auto& m : g_sent)
        if (m.first == &other && m.second.size() > 3 && m.second[0] == 51) {
            if (m.second[2] == 0 && m.second[3] == 0xa0) brewSent = true;     // key 0, zigzag(400) = a0 06
            if (m.second[2] == 2 && m.second[3] == 38) fuelSent = true;       // key 1, zigzag(19)
        }
    CHECK(brewSent && fuelSent);
    CHECK(trueBlockHashAt(kX, kY, kZ) == brewing::blockHash(true, true, false));
    for (int i = 0; i < 400; i++) brewing::tick();
    CHECK(is(st.slot[2], "potion", 1, 4) && st.slot[0].count == 9);
    CHECK(move(p, 1, BOT, 2, INV, 9) && is(p.mainInventory[9], "potion", 1, 4));
    CHECK(!move(other, 1, BOT, 2, INV, 0));                 // only one of the two gets it
    CHECK(brewing::existing(kOverworld, kX, kY, kZ) == &st);    // the block state changes kept the entity

    brewing::onClientClosed(p);
    CHECK(!move(p, 1, ING, 0, INV, 10) && st.slot[0].count == 9);
    CHECK(brewing::open(-1, sockaddr_in{}, p, kX, kY, kZ));
    p.posX = kX + 100.0f;
    CHECK(!move(p, 1, ING, 0, INV, 10) && st.slot[0].count == 9 && !p.brewWin.open);
}

// ---------------------------------------------------------------- saving, the map's entity, breaking, both hooks
static Tag num(uint8_t t, int64_t v) { Tag x; x.type = t; x.i = v; return x; }
static Tag str(const string& v) { Tag x; x.type = 8; x.s = v; return x; }

static void testSaveAndBreak(const fs::path& dir) {
    brewing::State& st = newStand();
    st.slot[0] = item("redstone", 3); st.slot[1] = item("potion", 1, 14); st.slot[4] = item("blaze_powder", 2);
    for (int i = 0; i < 101; i++) brewing::tick();
    brewing::touch(kOverworld, kX, kY, kZ);
    brewing::saveAll();
    brewing::forgetAll();
    loadBlockData(dir.string());
    brewing::State* back = brewing::stateAt(kOverworld, kX, kY, kZ);
    CHECK(back && back->brewTime == 300 && back->fuel == 19 && back->fuelTotal == 20 && back->brewing == "minecraft:redstone");
    CHECK(back && is(back->slot[0], "redstone", 3) && is(back->slot[1], "potion", 1, 14) && is(back->slot[4], "blaze_powder", 1));

    ClientState& viewer = openStand();
    const int before = dropped();
    recordBlockEdit(kX, kY, kZ, "minecraft:air");
    CHECK(dropped() == before + 3 && brewing::count() == 0 && !viewer.brewWin.open);
    CHECK(blockDataAt(kOverworld, kX, kY, kZ) == nullptr);
    recordBlockEdit(kX, kY, kZ, "minecraft:air");
    CHECK(dropped() == before + 3);

    // a map's "BrewingStand" entity
    placeStand(kX + 2);
    Tag e; e.type = 10;
    e.fields["id"] = str("BrewingStand"); e.fields["x"] = num(3, kX + 2); e.fields["y"] = num(3, kY); e.fields["z"] = num(3, kZ);
    e.fields["CookTime"] = num(2, 50); e.fields["FuelAmount"] = num(2, 7); e.fields["FuelTotal"] = num(2, 20);
    Tag items; items.type = 9; items.elemType = 10;
    auto add = [&](int slot, const char* name, int count, int aux) {
        Tag it; it.type = 10;
        it.fields["Slot"] = num(1, slot); it.fields["Name"] = str(name); it.fields["Count"] = num(1, count); it.fields["Damage"] = num(2, aux);
        items.list.push_back(it);
    };
    add(0, "minecraft:nether_wart", 4, 0); add(3, "minecraft:potion", 1, 0); add(4, "minecraft:blaze_powder", 5, 0);
    e.fields["Items"] = items;
    setBlockData(kOverworld, e);
    brewing::State* m = brewing::stateAt(kOverworld, kX + 2, kY, kZ);
    CHECK(m && m->brewTime == 50 && m->fuel == 7 && is(m->slot[0], "nether_wart", 4) && is(m->slot[3], "potion", 1) && m->slot[4].count == 5);
    brewing::tick();
    CHECK(m && m->brewTime == 49);

    // a stand nobody opened drops what its entity holds
    placeStand(kX + 4);
    e.fields["x"] = num(3, kX + 4);
    setBlockData(kOverworld, e);
    const int b2 = dropped();
    recordBlockEdit(kX + 4, kY, kZ, "minecraft:air");
    CHECK(dropped() == b2 + 3);

    // the furnace's hook still works beside the stand's
    recordBlockEdit(kX - 3, kY, kZ, "minecraft:furnace");
    furnace::State* f = furnace::stateAt(kOverworld, kX - 3, kY, kZ);
    CHECK(f != nullptr);
    if (f) f->slot[0] = item("sand", 1);
    const int b3 = dropped();
    recordBlockEdit(kX - 3, kY, kZ, "minecraft:air");
    CHECK(dropped() == b3 + 1);
}

// ---------------------------------------------------------------- placing and opening by right click
static void testItemUse() {
    brewing::forgetAll();
    recordBlockEdit(kX, kY - 1, kZ, "minecraft:stone");
    recordBlockEdit(kX, kY, kZ, "minecraft:air");
    ClientState& p = player();
    g_clients.assign(1, &p);
    p.mainInventory[0] = item("brewing_stand", 1);
    p.isOperator = true;                                     // lobby protection: only operators place blocks
    ItemUseTx tx;
    tx.actionType = 0; tx.bx = kX; tx.by = kY - 1; tx.bz = kZ; tx.face = 1; tx.hotbarSlot = 0;
    handleItemUse(-1, sockaddr_in{}, p, tx);
    CHECK(trueBlockAt(kX, kY, kZ) == "minecraft:brewing_stand" && trueBlockHashAt(kX, kY, kZ) == brewing::blockHash(false, false, false));
    CHECK(p.mainInventory[0].count == 0);
    tx.by = kY;
    handleItemUse(-1, sockaddr_in{}, p, tx);
    CHECK(p.brewWin.open);
}

// ---------------------------------------------------------------- CraftingData and its fallback stages
static vector<uint8_t> craftingData() {
    g_sent.clear();
    ClientState& p = player();
    sendCraftingData(-1, sockaddr_in{}, p);
    return g_sent.empty() ? vector<uint8_t>() : g_sent.back().second;
}
static void testCraftingData() {
    const vector<uint8_t> full = craftingData();
    // the tail: ... potion mixes, container mixes, reducers (0), clear (false). Check the container mixes byte by byte.
    vector<uint8_t> tail;
    writeVarInt(tail, 2);
    for (const char* n : {"potion", "gunpowder", "splash_potion", "splash_potion", "dragon_breath", "lingering_potion"})
        writeZigZag32(tail, itemIdForName(string("minecraft:") + n));
    tail.push_back(0); tail.push_back(0);
    CHECK(full.size() > tail.size() && vector<uint8_t>(full.end() - long(tail.size()), full.end()) == tail);
    vector<uint8_t> first;      // water + nether wart -> awkward, as it appears in the potion mix array
    const int32_t id = itemIdForName("minecraft:potion");
    for (int32_t v : {id, 0, itemIdForName("minecraft:nether_wart"), 0, id, 4}) writeZigZag32(first, v);
    vector<uint8_t> count;
    writeVarInt(count, uint32_t(potions::mixes().size() * 3));
    count.insert(count.end(), first.begin(), first.end());
    const auto at = search(full.begin(), full.end(), count.begin(), count.end());
    CHECK(at != full.end());

    handleCraftingDataViolation();                               // stage 1: the mixes and the cartography multi recipes go
    const vector<uint8_t> less = craftingData();
    // full = [head][4, four x (16 byte UUID + 3 byte id)][rest][mixes...]; less = [head][0][rest][two empty arrays, reducers, clear]
    const size_t multi = 4 * (16 + 3), prefix = size_t(at - full.begin());
    CHECK(less.size() == prefix - multi + 4);
    size_t head = 0;
    while (head < less.size() && less[head] == full[head]) head++;
    CHECK(full[head] == 4 && less[head] == 0);
    CHECK(less.size() > prefix - multi && equal(less.begin() + long(head) + 1, less.end() - 4, full.begin() + long(head + 1 + multi)));
    handleCraftingDataViolation();                               // then smithing, as before
    CHECK(craftingData().size() < less.size() && craftingData().size() > 1000);
    handleCraftingDataViolation();
    CHECK(craftingData().size() < 20);
}

int main() {
    getConfig();
    const fs::path dir = fs::temp_directory_path() / "lbcore_brewing_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    loadBlockEdits(dir.string());
    loadBlockData(dir.string());
    furnace::installHooks();
    brewing::installHooks();
    testRecipes();
    testTick();
    testScreen();
    testSaveAndBreak(dir);
    testItemUse();
    testCraftingData();
    fs::remove_all(dir);
    if (failures) { printf("%d brewing test(s) FAILED\n", failures); return 1; }
    printf("brewing tests passed\n");
    return 0;
}
