// Furnaces: the smelting and fuel tables, the vanilla tick, lit blocks, saving, breaking, the screen's item rules and
// anti-duplication (whole ItemStackRequests built byte by byte, plus a fuzz run that must never create or lose an item).
// No network: packets are stubbed and recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/ItemStackRequestPacket.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Server/Furnace.h"
#include "../LBBNet/Server/FurnaceUI.h"
#include "../LBBNet/Server/Smelting.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/ExperienceOrbs.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/World/WorldState.h"
#include "../LBNet/Server/Clients.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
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

constexpr int kX = 2000, kZ = 2000, kFloor = 100;       // a stone plate high above the terrain
static int g_saves = 0;
static void playerSaved(const ClientState&) { g_saves++; }

static Slot item(const char* name, int count) {
    Slot s;
    s.name = string("minecraft:") + name; s.count = uint16_t(count); s.stackNetworkId = 1;
    ResolvedItem ri;
    if (resolveItemName(s.name, 0, ri)) { s.aux = ri.aux; s.blockRuntimeId = ri.blockRuntimeId; }
    return s;
}
static int32_t furnaceHash(const char* name, const char* dir = "south") {
    return computeBlockHash(name, {{"minecraft:cardinal_direction", BlockStateValue::ofString(dir)}});
}
static void setFurnace(int x, int y, int z, const char* name = "minecraft:furnace") { recordBlockEdit(x, y, z, name, furnaceHash(name)); }
static void clearBox() {
    for (int x = kX - 6; x <= kX + 6; x++) for (int z = kZ - 6; z <= kZ + 6; z++) {
        recordBlockEdit(x, kFloor, z, "minecraft:stone");
        for (int y = kFloor + 1; y <= kFloor + 6; y++) recordBlockEdit(x, y, z, "minecraft:air");
    }
}

static ClientState g_p[3];
static int g_next = 0;
static ClientState& player(int32_t mode = gm::Survival) {
    ClientState& p = g_p[g_next++ % 3];
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.entityId = 2 + g_next; p.displayName = "P" + to_string(g_next);
    p.gameMode = mode; p.xuid = "10" + to_string(g_next);
    p.posX = kX + 0.5f; p.posY = kFloor + 1 + 1.62f; p.posZ = kZ + 0.5f;
    g_clients.clear();
    for (auto& c : g_p) if (c.spawned) g_clients.push_back(&c);
    return p;
}
static void newTest() { for (auto& c : g_p) c.spawned = false; g_clients.clear(); g_sent.clear(); furnace::forgetAll(); clearBox(); }

// ---------------------------------------------------------------- request builder (as in test_crafting)
static void slotInfo(vector<uint8_t>& b, uint8_t container, uint8_t slot, int32_t netId) {
    writeUByte(b, container); writeBool(b, false); writeUByte(b, slot);
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(uint32_t(netId) >> (8 * i)));
}
static vector<uint8_t> request(int32_t reqId, const function<void(vector<uint8_t>&, int&)>& actions) {
    vector<uint8_t> body; int n = 0;
    actions(body, n);
    vector<uint8_t> p = {0x93, 0x01};
    writeVarInt(p, 1); writeZigZag32(p, reqId); writeVarInt(p, uint32_t(n));
    p.insert(p.end(), body.begin(), body.end());
    writeVarInt(p, 0);
    for (int i = 0; i < 4; i++) p.push_back(0xff);
    return p;
}
static void actMove(vector<uint8_t>& b, int& n, bool take, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    writeVarInt(b, take ? 0 : 1); writeUByte(b, take ? 0 : 1); writeUByte(b, uint8_t(count)); slotInfo(b, sc, ss, 1); slotInfo(b, dc, ds, 0); n++;
}
static void actSwap(vector<uint8_t>& b, int& n, uint8_t ac, uint8_t as, uint8_t bc, uint8_t bs) {
    writeVarInt(b, 2); writeUByte(b, 2); slotInfo(b, ac, as, 1); slotInfo(b, bc, bs, 1); n++;
}
static bool lastOk() {
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it) { const auto& p = it->second; if (p.size() > 3 && p[0] == 0x94 && p[1] == 0x01) return p[3] == 0; }
    return false;
}
static bool move(ClientState& p, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    g_sent.clear();
    handleItemStackRequest(-1, sockaddr_in{}, p, request(7, [&](vector<uint8_t>& b, int& n) { actMove(b, n, true, count, sc, ss, dc, ds); }), 2);
    return lastOk();
}

static int total(const ClientState& p, const char* name, const furnace::State* f) {
    const string n = string("minecraft:") + name;
    int sum = 0;
    for (auto& s : p.mainInventory) if (s.name == n) sum += s.count;
    if (p.cursorItem.name == n) sum += p.cursorItem.count;
    if (p.offhandItem.name == n) sum += p.offhandItem.count;
    if (f) for (auto& s : f->slot) if (s.name == n) sum += s.count;
    return sum;
}
static int droppedCount() { return int(saveDroppedItems().list.size()); }

// ---------------------------------------------------------------- the data
static void testTables() {
    for (const smelting::Recipe& r : smelting::all()) {
        CHECK(itemIdForName(r.in) != 0);
        CHECK(itemIdForName(r.out) != 0);
        if (!itemIdForName(r.in) || !itemIdForName(r.out)) printf("   unknown item in recipe: %s -> %s\n", r.in.c_str(), r.out.c_str());
    }
    using smelting::Kind;
    CHECK(smelting::find("minecraft:iron_ore", Kind::Furnace) && smelting::find("minecraft:iron_ore", Kind::Blast) && !smelting::find("minecraft:iron_ore", Kind::Smoker));
    CHECK(smelting::find("minecraft:beef", Kind::Furnace) && smelting::find("minecraft:beef", Kind::Smoker) && !smelting::find("minecraft:beef", Kind::Blast));
    CHECK(smelting::find("minecraft:sand", Kind::Furnace) && !smelting::find("minecraft:sand", Kind::Blast) && !smelting::find("minecraft:sand", Kind::Smoker));
    CHECK(!smelting::find("minecraft:diamond", Kind::Furnace) && !smelting::find("minecraft:iron_ingot", Kind::Furnace));
    CHECK(string(smelting::find("minecraft:raw_gold", Kind::Blast)->out) == "minecraft:gold_ingot");
    CHECK(smelting::cookTicks(Kind::Furnace) == 200 && smelting::cookTicks(Kind::Blast) == 100 && smelting::cookTicks(Kind::Smoker) == 100);
    CHECK(smelting::fuelTicks("minecraft:coal") == 1600 && smelting::fuelTicks("minecraft:charcoal") == 1600);
    CHECK(smelting::fuelTicks("minecraft:oak_planks") == 300 && smelting::fuelTicks("minecraft:birch_log") == 300 && smelting::fuelTicks("minecraft:stick") == 100);
    CHECK(smelting::fuelTicks("minecraft:oak_slab") == 150 && smelting::fuelTicks("minecraft:wooden_sword") == 200 && smelting::fuelTicks("minecraft:white_wool") == 100);
    CHECK(smelting::fuelTicks("minecraft:lava_bucket") == 20000 && smelting::fuelTicks("minecraft:coal_block") == 16000 && smelting::fuelTicks("minecraft:blaze_rod") == 2400);
    CHECK(smelting::fuelTicks("minecraft:crimson_planks") == 0 && smelting::fuelTicks("minecraft:warped_stem") == 0 && smelting::fuelTicks("minecraft:diamond") == 0);
    CHECK(smelting::fuelTicks("minecraft:stone") == 0 && smelting::fuelTicks("") == 0);
    CHECK(string(smelting::fuelRemainder("minecraft:lava_bucket")) == "minecraft:bucket" && !smelting::fuelRemainder("minecraft:coal"));
    for (const char* n : {"minecraft:coal", "minecraft:oak_planks", "minecraft:lava_bucket", "minecraft:wooden_sword", "minecraft:oak_slab"}) CHECK(itemIdForName(n) != 0);
}

// ---------------------------------------------------------------- the tick
static void testTick() {
    using furnace::State;
    State f;
    f.slot[0] = item("sand", 9); f.slot[1] = item("coal", 1);
    for (int t = 0; t < 199; t++) furnace::tickState(f);
    CHECK(f.slot[2].count == 0 && f.cookTime == 199);
    CHECK(furnace::tickState(f) == false && f.slot[2].count == 1 && f.slot[2].name == "minecraft:glass" && f.slot[0].count == 8);
    CHECK(f.burnTime == 1600 - 199 && f.burnDuration == 1600 && f.slot[1].count == 0);   // the coal went into the fire on the first tick
    for (int t = 200; t < 1600; t++) furnace::tickState(f);
    CHECK(f.slot[2].count == 8 && f.slot[0].count == 1);                                 // one coal cooks eight items, no more
    const bool wentOut = furnace::tickState(f);
    CHECK(wentOut && f.burnTime == 0);
    for (int t = 0; t < 50; t++) furnace::tickState(f);
    CHECK(f.slot[2].count == 8 && f.slot[0].count == 1 && f.cookTime == 0);

    // Blast furnace and smoker are twice as fast.
    State b; b.kind = smelting::Kind::Blast; b.slot[0] = item("raw_iron", 2); b.slot[1] = item("coal", 1);
    for (int t = 0; t < 100; t++) furnace::tickState(b);
    CHECK(b.slot[2].count == 1 && b.slot[2].name == "minecraft:iron_ingot");
    State s; s.kind = smelting::Kind::Smoker; s.slot[0] = item("beef", 1); s.slot[1] = item("oak_planks", 1);
    for (int t = 0; t < 100; t++) furnace::tickState(s);
    CHECK(s.slot[2].name == "minecraft:cooked_beef" && s.slot[0].count == 0);
    State wrong; wrong.kind = smelting::Kind::Smoker; wrong.slot[0] = item("iron_ore", 1); wrong.slot[1] = item("coal", 1);
    for (int t = 0; t < 300; t++) furnace::tickState(wrong);
    CHECK(wrong.slot[2].count == 0 && wrong.slot[1].count == 1 && wrong.slot[0].count == 1);   // a smoker does not cook ore, and wastes no fuel

    // No input: the fuel stays. Nothing smeltable: the fuel stays.
    State idle; idle.slot[1] = item("coal", 3);
    for (int t = 0; t < 50; t++) furnace::tickState(idle);
    CHECK(idle.slot[1].count == 3 && idle.burnTime == 0);
    idle.slot[0] = item("diamond", 1);
    for (int t = 0; t < 50; t++) furnace::tickState(idle);
    CHECK(idle.slot[1].count == 3 && idle.slot[0].count == 1);

    // Output full, or a different item in it: cooking waits; the fire keeps burning down but progress is not made.
    State full; full.slot[0] = item("sand", 2); full.slot[1] = item("coal", 1); full.slot[2] = item("glass", 64);
    for (int t = 0; t < 300; t++) furnace::tickState(full);
    CHECK(full.slot[2].count == 64 && full.slot[0].count == 2 && full.slot[1].count == 1 && full.cookTime == 0);
    State mixed; mixed.slot[0] = item("sand", 2); mixed.slot[1] = item("coal", 1); mixed.slot[2] = item("cooked_beef", 3);
    for (int t = 0; t < 300; t++) furnace::tickState(mixed);
    CHECK(mixed.slot[2].count == 3 && mixed.slot[2].name == "minecraft:cooked_beef" && mixed.slot[0].count == 2);

    // Lava bucket: 100 items, and an empty bucket stays in the fuel slot.
    State lava; lava.slot[0] = item("cobblestone", 64); lava.slot[1] = item("lava_bucket", 1);
    furnace::tickState(lava);
    CHECK(lava.burnTime == 20000 && lava.slot[1].name == "minecraft:bucket" && lava.slot[1].count == 1);

    // Progress fades when the fire is out.
    State fade; fade.slot[0] = item("sand", 1); fade.cookTime = 50;
    furnace::tickState(fade);
    CHECK(fade.cookTime == 48);
    for (int t = 0; t < 40; t++) furnace::tickState(fade);
    CHECK(fade.cookTime == 0);

    // Taking the ingredient away resets the progress; the fire goes on.
    State pulled; pulled.slot[0] = item("sand", 1); pulled.slot[1] = item("coal", 1);
    for (int t = 0; t < 100; t++) furnace::tickState(pulled);
    pulled.slot[0] = Slot();
    furnace::tickState(pulled);
    CHECK(pulled.cookTime == 0 && pulled.burnTime > 0);

    CHECK(furnace::mayPlace(furnace::kFuel, item("coal", 1)) && !furnace::mayPlace(furnace::kFuel, item("diamond", 1)));
    CHECK(!furnace::mayPlace(furnace::kOutput, item("glass", 1)) && furnace::mayPlace(furnace::kIngredient, item("diamond", 1)));
}

// ---------------------------------------------------------------- in the world
static void testWorld(const fs::path& dir) {
    newTest();
    setFurnace(kX, kFloor + 1, kZ + 3, "minecraft:furnace");
    furnace::State* f = furnace::stateAt(kOverworld, kX, kFloor + 1, kZ + 3);
    CHECK(f && f->kind == smelting::Kind::Furnace && furnace::count() == 1);
    CHECK(!furnace::stateAt(kOverworld, kX, kFloor + 2, kZ + 3));                       // not a furnace
    CHECK(furnace::stateAt(kOverworld, kX, kFloor + 1, kZ + 3) == f);                   // adopted once
    f->slot[0] = item("raw_iron", 3); f->slot[1] = item("coal", 2);
    furnace::tickOnce();
    CHECK(trueBlockAt(kX, kFloor + 1, kZ + 3) == "minecraft:lit_furnace");
    CHECK(trueBlockHashAt(kX, kFloor + 1, kZ + 3) == furnaceHash("minecraft:lit_furnace"));       // same facing
    CHECK(furnace::existing(kOverworld, kX, kFloor + 1, kZ + 3) == f);                  // the lit change kept the entity
    f->burnTime = 1; f->slot[0] = Slot(); f->slot[1] = Slot();
    furnace::tickOnce();
    CHECK(trueBlockAt(kX, kFloor + 1, kZ + 3) == "minecraft:furnace");                   // fire out: the block is unlit again
    CHECK(trueBlockHashAt(kX, kFloor + 1, kZ + 3) == furnaceHash("minecraft:furnace"));

    // Other facing directions survive the switch.
    recordBlockEdit(kX + 1, kFloor + 1, kZ + 3, "minecraft:blast_furnace", furnaceHash("minecraft:blast_furnace", "east"));
    furnace::State* b = furnace::stateAt(kOverworld, kX + 1, kFloor + 1, kZ + 3);
    CHECK(b && b->kind == smelting::Kind::Blast);
    b->slot[0] = item("raw_gold", 1); b->slot[1] = item("coal", 1);
    furnace::tickOnce();
    CHECK(trueBlockAt(kX + 1, kFloor + 1, kZ + 3) == "minecraft:lit_blast_furnace" && trueBlockHashAt(kX + 1, kFloor + 1, kZ + 3) == furnaceHash("minecraft:lit_blast_furnace", "east"));

    // Saved to the world's block-data file and back.
    loadBlockData(dir.string());
    furnace::State* s = furnace::stateAt(kOverworld, kX + 1, kFloor + 1, kZ + 3);
    s->cookTime = 37;
    furnace::touch(kOverworld, kX + 1, kFloor + 1, kZ + 3);
    furnace::saveAll();
    CHECK(fs::exists(dir / "block_data.nbt"));
    furnace::forgetAll();
    loadBlockData(dir.string());
    furnace::State* back = furnace::stateAt(kOverworld, kX + 1, kFloor + 1, kZ + 3);
    CHECK(back && back->kind == smelting::Kind::Blast && back->cookTime == 37 && back->burnTime > 0 && back->slot[1].count == 0 && back->slot[0].name == "minecraft:raw_gold");
    CHECK(back->burnDuration == 1600 && back->slot[0].blockRuntimeId == s->slot[0].blockRuntimeId);

    // The saved entity of a map in the map's own format is adopted too (items, cook progress).
    Tag e;
    e.type = 10;
    auto num = [](uint8_t t, int64_t v) { Tag x; x.type = t; x.i = v; return x; };
    auto str = [](const string& v) { Tag x; x.type = 8; x.s = v; return x; };
    e.fields["id"] = str("Smoker"); e.fields["x"] = num(3, kX + 2); e.fields["y"] = num(3, kFloor + 1); e.fields["z"] = num(3, kZ + 3);
    e.fields["CookTime"] = num(2, 20); e.fields["BurnTime"] = num(2, 500); e.fields["BurnDuration"] = num(2, 1600);
    Tag items; items.type = 9; items.elemType = 10;
    Tag it; it.type = 10;
    it.fields["Slot"] = num(1, 0); it.fields["Name"] = str("minecraft:porkchop"); it.fields["Count"] = num(1, 7); it.fields["Damage"] = num(2, 0);
    items.list.push_back(it);
    Tag it2; it2.type = 10;
    it2.fields["Slot"] = num(1, 2); it2.fields["Name"] = str("minecraft:cooked_porkchop"); it2.fields["Count"] = num(1, 2); it2.fields["Damage"] = num(2, 0);
    items.list.push_back(it2);
    e.fields["Items"] = items;
    setBlockData(kOverworld, e);
    recordBlockEdit(kX + 2, kFloor + 1, kZ + 3, "minecraft:smoker", furnaceHash("minecraft:smoker"));   // (keeps nothing: a new block)
    setBlockData(kOverworld, e);
    furnace::State* m = furnace::stateAt(kOverworld, kX + 2, kFloor + 1, kZ + 3);
    CHECK(m && m->kind == smelting::Kind::Smoker && m->cookTime == 20 && m->burnTime == 500 && m->slot[0].name == "minecraft:porkchop" &&
          m->slot[0].count == 7 && m->slot[2].count == 2);
    furnace::tickOnce();
    CHECK(trueBlockAt(kX + 2, kFloor + 1, kZ + 3) == "minecraft:lit_smoker");          // saved mid-fire: lit again
    CHECK(m->cookTime == 21 && m->burnTime == 499);
}

static void testBreaking(const fs::path& dir) {
    newTest();
    loadBlockData(dir.string());
    setFurnace(kX, kFloor + 1, kZ + 3);
    furnace::State* f = furnace::stateAt(kOverworld, kX, kFloor + 1, kZ + 3);
    f->slot[0] = item("sand", 5); f->slot[1] = item("coal", 3); f->slot[2] = item("glass", 12);
    furnace::touch(kOverworld, kX, kFloor + 1, kZ + 3);
    furnace::saveAll();
    CHECK(blockDataAt(kOverworld, kX, kFloor + 1, kZ + 3) != nullptr);
    const int before = droppedCount();
    ClientState& viewer = player();
    CHECK(furnace::open(-1, sockaddr_in{}, viewer, kX, kFloor + 1, kZ + 3));
    CHECK(viewer.furnaceWin.open);
    recordBlockEdit(kX, kFloor + 1, kZ + 3, "minecraft:air");                            // broken
    CHECK(droppedCount() == before + 3);                                                 // the three stacks, once
    CHECK(furnace::count() == 0 && blockDataAt(kOverworld, kX, kFloor + 1, kZ + 3) == nullptr);
    CHECK(!viewer.furnaceWin.open);                                                      // the screen closed
    recordBlockEdit(kX, kFloor + 1, kZ + 3, "minecraft:air");
    CHECK(droppedCount() == before + 3);                                                 // nothing the second time
    // A furnace nobody opened: what the saved entity holds is dropped.
    Tag e; e.type = 10;
    auto num = [](uint8_t t, int64_t v) { Tag x; x.type = t; x.i = v; return x; };
    auto str = [](const string& v) { Tag x; x.type = 8; x.s = v; return x; };
    e.fields["id"] = str("Furnace"); e.fields["x"] = num(3, kX + 4); e.fields["y"] = num(3, kFloor + 1); e.fields["z"] = num(3, kZ + 3);
    Tag items; items.type = 9; items.elemType = 10;
    Tag it; it.type = 10; it.fields["Slot"] = num(1, 1); it.fields["Name"] = str("minecraft:coal"); it.fields["Count"] = num(1, 9); it.fields["Damage"] = num(2, 0);
    items.list.push_back(it); e.fields["Items"] = items;
    setFurnace(kX + 4, kFloor + 1, kZ + 3);
    setBlockData(kOverworld, e);
    recordBlockEdit(kX + 4, kFloor + 1, kZ + 3, "minecraft:air");
    CHECK(droppedCount() == before + 4);
    // Replacing a furnace with another kind drops too; turning it into its lit self does not.
    setFurnace(kX + 5, kFloor + 1, kZ + 3);
    furnace::State* g = furnace::stateAt(kOverworld, kX + 5, kFloor + 1, kZ + 3);
    g->slot[0] = item("sand", 1);
    recordBlockEdit(kX + 5, kFloor + 1, kZ + 3, "minecraft:lit_furnace", furnaceHash("minecraft:lit_furnace"));
    CHECK(droppedCount() == before + 4 && furnace::existing(kOverworld, kX + 5, kFloor + 1, kZ + 3));
    recordBlockEdit(kX + 5, kFloor + 1, kZ + 3, "minecraft:smoker", furnaceHash("minecraft:smoker"));
    CHECK(droppedCount() == before + 5 && !furnace::existing(kOverworld, kX + 5, kFloor + 1, kZ + 3));
}

// ---------------------------------------------------------------- the screen
static void testScreen() {
    newTest();
    setFurnace(kX, kFloor + 1, kZ + 2);
    ClientState& p = player();
    p.mainInventory[0] = item("coal", 10);
    p.mainInventory[1] = item("iron_ore", 20);
    p.mainInventory[2] = item("diamond", 3);
    p.mainInventory[3] = item("stick", 5);
    CHECK(!furnace::open(-1, sockaddr_in{}, p, kX, kFloor + 1, kZ + 12));              // not a furnace / too far
    CHECK(furnace::open(-1, sockaddr_in{}, p, kX, kFloor + 1, kZ + 2));
    bool sawOpen = false, sawContent = false;
    for (auto& s : g_sent) { if (s.second[0] == 46 && s.second[1] == furnace::kWindowId && s.second[2] == 2) sawOpen = true; if (s.second[0] == 49) sawContent = true; }
    CHECK(sawOpen && sawContent);
    furnace::State* f = furnace::existing(kOverworld, kX, kFloor + 1, kZ + 2);
    g_saves = 0;
    furnace::setPlayerSaveHook(playerSaved);

    // Fuel into the fuel slot, ore into the ingredient slot.
    CHECK(move(p, 10, 29, 0, furnace::kContainerFuel, 1));
    CHECK(f->slot[1].count == 10 && p.mainInventory[0].count == 0 && f->slot[1].name == "minecraft:coal");
    CHECK(g_saves == 1);                                                                 // the player was saved with the furnace
    CHECK(move(p, 20, 29, 1, furnace::kContainerIngredient, 0));
    CHECK(f->slot[0].count == 20 && p.mainInventory[1].count == 0);
    // Not allowed: a diamond as fuel, anything into the output.
    CHECK(!move(p, 3, 29, 2, furnace::kContainerFuel, 1));
    CHECK(!move(p, 3, 29, 2, furnace::kContainerResult, 2));
    CHECK(f->slot[1].count == 10 && f->slot[2].count == 0 && p.mainInventory[2].count == 3);
    // Sticks burn: allowed into the fuel slot only if the slot has coal? No: different item, so the move fails.
    CHECK(!move(p, 5, 29, 3, furnace::kContainerFuel, 1));
    CHECK(f->slot[1].name == "minecraft:coal" && p.mainInventory[3].count == 5);
    // Cook a few items, take the output; asking for more than is there gives what is there.
    for (int t = 0; t < 600; t++) furnace::tickOnce();
    CHECK(f->slot[2].count == 3 && f->slot[2].name == "minecraft:iron_ingot");
    const int ingotsBefore = total(p, "iron_ingot", f), oreBefore = total(p, "iron_ore", f);
    CHECK(move(p, 64, furnace::kContainerResult, 2, 29, 5));
    CHECK(p.mainInventory[5].count == 3 && f->slot[2].count == 0 && p.mainInventory[5].name == "minecraft:iron_ingot");
    CHECK(total(p, "iron_ingot", f) == ingotsBefore && total(p, "iron_ore", f) == oreBefore);
    CHECK(!move(p, 1, furnace::kContainerResult, 2, 29, 6));                             // nothing left: no free item
    CHECK(p.mainInventory[6].count == 0);
    // The same request twice moves things once.
    p.mainInventory[7] = item("coal", 4);
    const int fuelBefore = f->slot[1].count;
    CHECK(move(p, 4, 29, 7, furnace::kContainerFuel, 1));
    CHECK(!move(p, 4, 29, 7, furnace::kContainerFuel, 1));
    CHECK(f->slot[1].count == fuelBefore + 4 && p.mainInventory[7].count == 0);
    // Swap: a diamond for the ingredient is fine, for the fuel it is not.
    g_sent.clear();
    handleItemStackRequest(-1, sockaddr_in{}, p, request(8, [&](vector<uint8_t>& b, int& n) { actSwap(b, n, 29, 2, furnace::kContainerFuel, 1); }), 2);
    CHECK(!lastOk() && p.mainInventory[2].name == "minecraft:diamond" && p.mainInventory[2].count == 3);
    // A request after the screen was closed changes nothing.
    furnace::onClientClosed(p);
    const int c0 = f->slot[1].count;
    CHECK(!move(p, 1, furnace::kContainerFuel, 1, 29, 8));
    CHECK(f->slot[1].count == c0 && p.mainInventory[8].count == 0);
    // Walking away closes it, and the cursor comes back.
    CHECK(furnace::open(-1, sockaddr_in{}, p, kX, kFloor + 1, kZ + 2));
    p.cursorItem = item("glass", 2);
    p.posX += 30;
    furnace::tickOnce();
    CHECK(!p.furnaceWin.open && p.cursorItem.count == 0 && total(p, "glass", f) == 2);
    p.posX -= 30;
    // Spectators and the dead cannot open it.
    ClientState& dead = player();
    dead.vit.dead = true;
    CHECK(!furnace::open(-1, sockaddr_in{}, dead, kX, kFloor + 1, kZ + 2));
    furnace::setPlayerSaveHook(nullptr);
}


static void testStoredXp() {
    newTest();
    setFurnace(kX, kFloor + 1, kZ + 2);
    ClientState& p = player();
    CHECK(furnace::open(-1, sockaddr_in{}, p, kX, kFloor + 1, kZ + 2));
    furnace::State* f = furnace::stateAt(kOverworld, kX, kFloor + 1, kZ + 2);
    CHECK(f != nullptr);
    f->slot[2] = item("iron_ingot", 3);
    f->xp = 4.0f;
    const size_t before = orbs::count();
    CHECK(move(p, 3, furnace::kContainerResult, 2, 29, 0));       // take the ingots: the stored XP comes out as orbs
    CHECK(orbs::count() > before && f->xp == 0.0f);
    // Moving something that is not the result pays nothing.
    f->xp = 6.0f;
    f->slot[0] = item("sand", 4);
    p.mainInventory[3] = item("coal", 8);
    const size_t mid = orbs::count();
    CHECK(move(p, 8, 29, 3, furnace::kContainerFuel, 1));
    CHECK(orbs::count() == mid && f->xp == 6.0f);
}

static void testTwoViewers() {
    newTest();
    setFurnace(kX, kFloor + 1, kZ + 2);
    ClientState& a = player();
    ClientState& b = player();
    a.mainInventory[0] = item("coal", 5); a.mainInventory[1] = item("sand", 5);
    CHECK(furnace::open(-1, sockaddr_in{}, a, kX, kFloor + 1, kZ + 2) && furnace::open(-1, sockaddr_in{}, b, kX, kFloor + 1, kZ + 2));
    CHECK(move(a, 5, 29, 0, furnace::kContainerFuel, 1));
    bool bSawSlot = false;
    for (auto& s : g_sent) if (s.first == &b && s.second[0] == 50) bSawSlot = true;      // InventorySlot for the other viewer
    CHECK(bSawSlot);
    CHECK(move(a, 5, 29, 1, furnace::kContainerIngredient, 0));
    g_sent.clear();
    for (int t = 0; t < 200; t++) furnace::tickOnce();
    bool progress = false, output = false;
    for (auto& s : g_sent) if (s.first == &b) { if (s.second[0] == 51) progress = true; if (s.second[0] == 50) output = true; }
    CHECK(progress && output);
    // Both reach for the same output: one gets it, the other nothing.
    CHECK(move(b, 1, furnace::kContainerResult, 2, 29, 0));
    CHECK(!move(a, 1, furnace::kContainerResult, 2, 29, 2));
    CHECK(total(a, "glass", nullptr) + total(b, "glass", nullptr) == 1);
}

// Random moves between the inventory, the furnace slots and the cursor: whatever is asked, items are never created or lost.
static void testFuzz() {
    newTest();
    setFurnace(kX, kFloor + 1, kZ + 2);
    ClientState& p = player();
    p.mainInventory[0] = item("coal", 30); p.mainInventory[1] = item("coal", 50); p.mainInventory[2] = item("sand", 64);
    p.mainInventory[3] = item("sand", 10); p.mainInventory[4] = item("glass", 40); p.mainInventory[5] = item("diamond", 7);
    p.mainInventory[6] = item("lava_bucket", 1); p.mainInventory[7] = item("stick", 9);
    furnace::open(-1, sockaddr_in{}, p, kX, kFloor + 1, kZ + 2);
    furnace::State* f = furnace::existing(kOverworld, kX, kFloor + 1, kZ + 2);
    f->slot[2] = item("glass", 20);
    const char* names[] = {"coal", "sand", "glass", "diamond", "lava_bucket", "stick"};
    int before[6];
    for (int i = 0; i < 6; i++) before[i] = total(p, names[i], f);
    mt19937 rng(12345);
    const uint8_t containers[] = {29, 29, 29, furnace::kContainerFuel, furnace::kContainerIngredient, furnace::kContainerResult, 59};
    int accepted = 0;
    for (int i = 0; i < 4000; i++) {
        const uint8_t sc = containers[rng() % 7], dc = containers[rng() % 7];
        const uint8_t ss = sc == 29 ? uint8_t(rng() % 36) : uint8_t(rng() % 3), ds = dc == 29 ? uint8_t(rng() % 36) : uint8_t(rng() % 3);
        const int count = int(rng() % 70);
        g_sent.clear();
        const int kind = int(rng() % 3);
        handleItemStackRequest(-1, sockaddr_in{}, p, request(10 + i, [&](vector<uint8_t>& b, int& n) {
            if (kind == 2) actSwap(b, n, sc, ss, dc, ds); else actMove(b, n, kind == 0, count, sc, ss, dc, ds);
        }), 2);
        if (lastOk()) accepted++;
        if (i % 7 == 0) furnace::tickOnce();                                              // smelting changes things too
    }
    // Sand became glass, coal was burned: those are legal. The items that cannot change: diamonds, sticks, lava buckets (a
    // lava bucket may only turn into an empty bucket when it burns, never into more).
    CHECK(total(p, "diamond", f) == before[3]);
    CHECK(total(p, "stick", f) == before[5]);
    CHECK(total(p, "sand", f) + total(p, "glass", f) == before[1] + before[2]);
    CHECK(total(p, "coal", f) <= before[0]);
    CHECK(total(p, "lava_bucket", f) + total(p, "bucket", f) == before[4] + 0);
    printf("   fuzz: %d of 4000 requests accepted\n", accepted);
}

// ---------------------------------------------------------------- lobby protection
static void testLobby() {
    newTest();
    const fs::path props = fs::temp_directory_path() / "lbcore_furnace_props";
    ofstream(props) << "lobby-protection=true\n";
    loadConfig(props.string());
    setFurnace(kX, kFloor + 1, kZ + 2);
    ItemUseTx tx;
    tx.actionType = 0; tx.bx = kX; tx.by = kFloor + 1; tx.bz = kZ + 2; tx.face = 1;
    ClientState& visitor = player();
    handleItemUse(-1, sockaddr_in{}, visitor, tx);
    CHECK(!visitor.furnaceWin.open);                                                     // visitors cannot open containers
    ClientState& op = player();
    op.isOperator = true;
    handleItemUse(-1, sockaddr_in{}, op, tx);
    CHECK(op.furnaceWin.open);
    ofstream(props) << "lobby-protection=false\n";
    loadConfig(props.string());
    ClientState& other = player();
    handleItemUse(-1, sockaddr_in{}, other, tx);
    CHECK(other.furnaceWin.open);
    ClientState& spectator = player(gm::Spectator);
    handleItemUse(-1, sockaddr_in{}, spectator, tx);
    CHECK(!spectator.furnaceWin.open);
    fs::remove(props);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_furnace_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    loadBlockEdits(dir.string());
    loadBlockData(dir.string());
    furnace::installHooks();
    testTables();
    testTick();
    testWorld(dir);
    testBreaking(dir);
    testScreen();
    testTwoViewers();
    testStoredXp();
    testFuzz();
    testLobby();
    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "furnace tests passed\n", failures);
    return failures != 0;
}
