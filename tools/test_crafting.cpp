// Crafting: the recipe table, matching (shaped, mirrored, offset, shapeless, tags), taking items, results, remainders,
// anti-duplication and giving items back -- plus whole ItemStackRequests built byte by byte. No network: packets are stubbed.
#include "../Config/Config.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/ItemStackIO.h"
#include "../LBBNet/Packets/ItemStackRequestPacket.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Packets/CraftingDataPacket.h"
#include "../LBBNet/Server/Crafting.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cstdio>
#include <set>

using namespace std;
typedef ClientState::ItemStackSlot Slot;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static vector<vector<uint8_t>> g_sent;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>& p) { g_sent.push_back(p); }
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static Slot item(const char* name, int count, int aux = 0, const string& nbt = "") {
    Slot s;
    s.name = string("minecraft:") + name; s.count = uint16_t(count); s.aux = uint32_t(aux); s.nbt = nbt; s.stackNetworkId = 1;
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
static int countIn(const ClientState& p, const char* name) {
    int n = 0;
    const string full = string("minecraft:") + name;
    for (const Slot& s : p.mainInventory) if (s.name == full) n += s.count;
    return n;
}
static int gridCount(const ClientState& p) { int n = 0; for (const Slot& g : p.craftGrid) n += g.count; return n; }
// Puts items into the 2x2 grid (cells 0..3) or, with table=true, the 3x3 grid (cells 0..8).
static void put(ClientState& p, int cell, const Slot& s) { p.craftGrid[(p.craftTableOpen ? 4 : 0) + cell] = s; }
static uint32_t idOf(const char* recipe) {
    for (const crafting::Recipe& r : crafting::recipes()) if (r.id == string("minecraft:") + recipe) return r.netId;
    return 0;
}
static void openTable(ClientState& p) { p.craftTableOpen = true; }

// ---------------------------------------------------------------- request builder
static void slotInfo(vector<uint8_t>& b, uint8_t container, uint8_t slot, int32_t netId) {
    writeUByte(b, container); writeBool(b, false); writeUByte(b, slot);
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(uint32_t(netId) >> (8 * i)));
}
static vector<uint8_t> request(int32_t reqId, const function<void(vector<uint8_t>&, int&)>& actions) {
    vector<uint8_t> body; int n = 0;
    actions(body, n);
    vector<uint8_t> p = {0x93, 0x01};
    writeVarInt(p, 1);                       // one request
    writeZigZag32(p, reqId);
    writeVarInt(p, uint32_t(n));
    p.insert(p.end(), body.begin(), body.end());
    writeVarInt(p, 0);                       // strings to filter
    for (int i = 0; i < 4; i++) p.push_back(0xff);
    return p;
}
static void actCraft(vector<uint8_t>& b, int& n, uint32_t recipe, int times) { writeVarInt(b, 10); writeUByte(b, 12); writeVarInt(b, recipe); writeUByte(b, uint8_t(times)); n++; }
static void actConsume(vector<uint8_t>& b, int& n, int count, uint8_t container, uint8_t slot) { writeVarInt(b, 5); writeUByte(b, 5); writeUByte(b, uint8_t(count)); slotInfo(b, container, slot, 1); n++; }
static void actTake(vector<uint8_t>& b, int& n, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    writeVarInt(b, 0); writeUByte(b, 0); writeUByte(b, uint8_t(count)); slotInfo(b, sc, ss, 1); slotInfo(b, dc, ds, 0); n++;
}
static void run(ClientState& p, const vector<uint8_t>& pkt) { handleItemStackRequest(-1, sockaddr_in{}, p, pkt, 2); }
static bool lastResponseOk() {
    // ItemStackResponse: id 148 (2 bytes as varuint), count, result byte
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it) if (it->size() > 3 && (*it)[0] == 0x94 && (*it)[1] == 0x01) return (*it)[3] == 0;
    return false;
}

int main() {
    getConfig();

    // ---------------------------------------------------------------- the table itself
    {
        const auto& rs = crafting::recipes();
        CHECK(rs.size() > 900);
        set<uint32_t> ids; set<string> names; int badOut = 0, badIn = 0, selfFail = 0;
        for (const crafting::Recipe& r : rs) {
            ids.insert(r.netId); names.insert(r.id);
            if (itemIdForName(r.out) == 0) badOut++;
            // build a grid straight from the recipe and check the recipe finds itself
            vector<Slot> cells; int gw, gh;
            if (r.shaped) { gw = r.w; gh = r.h; } else { gw = 3; gh = 3; }
            cells.assign(size_t(gw * gh), Slot());
            size_t k = 0;
            for (size_t i = 0; i < r.in.size(); i++) {
                const crafting::Ingredient& g = r.in[i];
                if (g.empty) continue;
                string nm = g.name;
                if (g.isTag) { nm.clear(); for (const char* cand : {"oak_planks", "oak_log", "coal", "oak_slab", "cobblestone", "soul_sand", "white_wool", "sand", "vine", "undyed_shulker_box", "bundle", "white_harness"}) if (crafting::tagContains(g.name, string("minecraft:") + cand)) { nm = string("minecraft:") + cand; break; } }
                if (nm.empty() || itemIdForName(nm) == 0) { badIn++; continue; }
                Slot s; s.name = nm; s.count = 1; s.aux = g.anyAux ? 0 : uint32_t(g.aux);
                if (r.shaped) cells[i] = s; else cells[k++] = s;
            }
            vector<const Slot*> ptr; for (const Slot& c : cells) ptr.push_back(&c);
            vector<int> used;
            if (!crafting::matches(r, ptr.data(), gw, gh, used)) { selfFail++; if (selfFail < 5) printf("  recipe does not match itself: %s\n", r.id.c_str()); }
        }
        CHECK(ids.size() == rs.size());
        CHECK(names.size() == rs.size());
        CHECK(badOut == 0);
        CHECK(badIn == 0);
        CHECK(selfFail == 0);
        CHECK(crafting::recipeByNetId(0) == nullptr);
        CHECK(crafting::recipeByNetId(1) != nullptr);
        CHECK(crafting::recipeByNetId(1000000) == nullptr);
    }

    // ---------------------------------------------------------------- matching
    {
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:oak_planks" && r->count == 4);
    }
    {   // sticks: two planks one above the other, anywhere in the grid, any kinds of planks
        ClientState& p = fresh();
        put(p, 1, item("oak_planks", 1)); put(p, 3, item("birch_planks", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:stick" && r->count == 4);
    }
    {   // a pickaxe needs the 3x3 grid and cannot be made in the 2x2 one
        ClientState& p = fresh();
        for (int i = 0; i < 3; i++) put(p, i, item("cobblestone", 1));
        put(p, 4, item("stick", 1)); put(p, 7, item("stick", 1));
        const Slot* grid2x2[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        CHECK(crafting::findRecipe(grid2x2, 2, 2, used) == nullptr);
        openTable(p);
        ClientState& q = fresh(); openTable(q);
        for (int i = 0; i < 3; i++) put(q, i, item("cobblestone", 1));
        put(q, 4, item("stick", 1)); put(q, 7, item("stick", 1));
        const Slot* big[9]; for (int i = 0; i < 9; i++) big[i] = &q.craftGrid[4 + i];
        const crafting::Recipe* r = crafting::findRecipe(big, 3, 3, used);
        CHECK(r && r->out == "minecraft:stone_pickaxe");
    }
    {   // an axe mirrored, and shifted to the bottom-right corner of the 3x3 grid
        ClientState& q = fresh(); openTable(q);
        put(q, 1, item("iron_ingot", 1)); put(q, 2, item("iron_ingot", 1)); put(q, 4, item("stick", 1)); put(q, 5, item("iron_ingot", 1)); put(q, 7, item("stick", 1));
        // "II / SI / S" is the mirror image of the axe pattern "II / IS / S"
        const Slot* big[9]; for (int i = 0; i < 9; i++) big[i] = &q.craftGrid[4 + i];
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(big, 3, 3, used);
        CHECK(r && r->out == "minecraft:iron_axe");
    }
    {   // one extra item in the grid: no craft
        ClientState& p = fresh();
        put(p, 0, item("oak_planks", 1)); put(p, 1, item("oak_planks", 1)); put(p, 2, item("oak_planks", 1)); put(p, 3, item("oak_planks", 1));
        put(p, 3, item("dirt", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        CHECK(crafting::findRecipe(cells, 2, 2, used) == nullptr);
    }

    // ---------------------------------------------------------------- crafting from the grid
    {
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 3));
        crafting::CraftResult r = crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 2);
        CHECK(r.ok);
        CHECK(p.craftGrid[0].count == 1);
        CHECK(p.pendingCreatedOutput.name == "minecraft:oak_planks" && p.pendingCreatedOutput.count == 8);
        CHECK(p.craftOutputPending);
        // a second craft before the result was taken is refused, and takes nothing
        crafting::CraftResult r2 = crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 1);
        CHECK(!r2.ok);
        CHECK(p.craftGrid[0].count == 1);
        CHECK(p.pendingCreatedOutput.count == 8);
    }
    {   // not enough items for the requested number of crafts: nothing changes
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 1));
        CHECK(!crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 2).ok);
        CHECK(p.craftGrid[0].count == 1 && p.pendingCreatedOutput.count == 0);
    }
    {   // a client that names a recipe that does not match its grid gets nothing (this is the duplication attempt)
        ClientState& p = fresh();
        put(p, 0, item("dirt", 1));
        CHECK(!crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 1).ok);
        CHECK(!crafting::craftFromGrid(p, 99999, 1).ok);
        CHECK(!crafting::craftFromGrid(p, 0, 1).ok);
        CHECK(p.craftGrid[0].count == 1 && p.pendingCreatedOutput.count == 0);
    }
    {   // a result bigger than a stack is refused
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 64));
        CHECK(!crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 17).ok);   // 17 x 4 = 68
        CHECK(crafting::craftFromGrid(p, idOf("oak_planks_from_oak_log"), 16).ok);    // 16 x 4 = 64
        CHECK(p.pendingCreatedOutput.count == 64 && p.craftGrid[0].count == 48);
    }
    {   // dyes
        ClientState& p = fresh();
        put(p, 0, item("red_dye", 1)); put(p, 1, item("yellow_dye", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:orange_dye" && r->count == 2);
    }
    {   // a coloured bed carries its colour in the item data
        ClientState& p = fresh(); openTable(p);
        for (int i = 0; i < 3; i++) put(p, i, item("red_wool", 1));
        for (int i = 3; i < 6; i++) put(p, i, item("oak_planks", 1));
        const Slot* big[9]; for (int i = 0; i < 9; i++) big[i] = &p.craftGrid[4 + i];
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(big, 3, 3, used);
        CHECK(r && r->out == "minecraft:bed" && r->aux == 14);       // red wool = 14
        CHECK(crafting::craftFromGrid(p, r->netId, 1).ok);
        CHECK(p.pendingCreatedOutput.name == "minecraft:bed" && p.pendingCreatedOutput.aux == 14);
    }
    {   // leather armor: plain gets dyed (and gets its colour), armor that already has data (enchants) is left alone
        ClientState& p = fresh();
        put(p, 0, item("leather_helmet", 1, 0)); put(p, 1, item("blue_dye", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:leather_helmet" && !r->nbt.empty());
        ClientState& q = fresh();
        put(q, 0, item("leather_helmet", 1, 0, string("\x0a\x00\x00\x00", 4))); put(q, 1, item("blue_dye", 1));
        const Slot* c2[4] = {&q.craftGrid[0], &q.craftGrid[1], &q.craftGrid[2], &q.craftGrid[3]};
        CHECK(crafting::findRecipe(c2, 2, 2, used) == nullptr);
    }
    {   // a shulker box keeps its contents when dyed
        ClientState& p = fresh();
        put(p, 0, item("undyed_shulker_box", 1, 0, "CONTENTS")); put(p, 1, item("red_dye", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:red_shulker_box");
        CHECK(crafting::craftFromGrid(p, r->netId, 1).ok);
        CHECK(p.pendingCreatedOutput.nbt == "CONTENTS");
    }
    {   // fireworks carry their flight time
        ClientState& p = fresh();
        put(p, 0, item("paper", 1)); put(p, 1, item("gunpowder", 1)); put(p, 2, item("gunpowder", 1));
        const Slot* cells[4] = {&p.craftGrid[0], &p.craftGrid[1], &p.craftGrid[2], &p.craftGrid[3]};
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(cells, 2, 2, used);
        CHECK(r && r->out == "minecraft:firework_rocket" && r->count == 3 && !r->nbt.empty());
    }
    {   // remainders: a cake leaves three empty buckets
        ClientState& p = fresh(); openTable(p);
        for (int i = 0; i < 3; i++) put(p, i, item("milk_bucket", 1));
        put(p, 3, item("sugar", 1)); put(p, 4, item("egg", 1)); put(p, 5, item("sugar", 1));
        for (int i = 6; i < 9; i++) put(p, i, item("wheat", 1));
        const Slot* big[9]; for (int i = 0; i < 9; i++) big[i] = &p.craftGrid[4 + i];
        vector<int> used;
        const crafting::Recipe* r = crafting::findRecipe(big, 3, 3, used);
        CHECK(r && r->out == "minecraft:cake");
        CHECK(crafting::craftFromGrid(p, r->netId, 1).ok);
        CHECK(countIn(p, "bucket") == 3);
        CHECK(gridCount(p) == 0);
    }

    // ---------------------------------------------------------------- auto craft (recipe book / shift click)
    {
        ClientState& p = fresh();
        p.mainInventory[5] = item("oak_planks", 6);
        p.mainInventory[9] = item("birch_planks", 4);
        crafting::CraftResult r = crafting::craftAuto(p, idOf("crafting_table"), 1);
        CHECK(r.ok && p.pendingCreatedOutput.name == "minecraft:crafting_table");
        CHECK(countIn(p, "oak_planks") + countIn(p, "birch_planks") == 6);   // four planks used
        // not enough: nothing is taken
        ClientState& q = fresh();
        q.mainInventory[5] = item("oak_planks", 3);
        CHECK(!crafting::craftAuto(q, idOf("crafting_table"), 1).ok);
        CHECK(countIn(q, "oak_planks") == 3);
        // three times: needs twelve
        ClientState& t = fresh();
        t.mainInventory[0] = item("oak_planks", 12);
        CHECK(crafting::craftAuto(t, idOf("crafting_table"), 3).ok && countIn(t, "oak_planks") == 0 && t.pendingCreatedOutput.count == 3);
        // the 3x3 recipe cannot be auto-crafted without the table
        ClientState& u = fresh();
        u.mainInventory[0] = item("oak_planks", 64);
        CHECK(!crafting::craftAuto(u, idOf("chest"), 1).ok);
        openTable(u);
        CHECK(crafting::craftAuto(u, idOf("chest"), 1).ok && countIn(u, "oak_planks") == 56);
    }

    // ---------------------------------------------------------------- giving things back
    {
        ClientState& p = fresh();
        put(p, 0, item("diamond", 5)); put(p, 2, item("stick", 3));
        p.cursorItem = item("dirt", 9);
        p.pendingCreatedOutput = item("bread", 2); p.craftOutputPending = true;
        crafting::returnItems(p, false);
        CHECK(gridCount(p) == 0 && p.cursorItem.count == 0 && p.pendingCreatedOutput.count == 0 && !p.craftOutputPending);
        CHECK(countIn(p, "diamond") == 5 && countIn(p, "stick") == 3 && countIn(p, "dirt") == 9 && countIn(p, "bread") == 2);
    }
    {   // a creative-menu item waiting in the output slot is NOT given back (it was never paid for)
        ClientState& p = fresh();
        p.pendingCreatedOutput = item("diamond_block", 64);
        crafting::returnItems(p, false);
        CHECK(countIn(p, "diamond_block") == 0);
    }
    {   // a full inventory: the rest is dropped, nothing disappears
        ClientState& p = fresh();
        for (Slot& s : p.mainInventory) s = item("cobblestone", 64);
        put(p, 0, item("diamond", 7));
        const uint64_t before = droppedItemsRevision();
        crafting::returnItems(p, false);
        CHECK(gridCount(p) == 0);
        CHECK(droppedItemsRevision() != before);
    }

    // ---------------------------------------------------------------- whole requests, byte by byte
    {   // craft planks from a log: CraftRecipe, Consume of the log, Take of the result -- the log is used up ONCE
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 1));
        const uint32_t rid = idOf("oak_planks_from_oak_log");
        run(p, request(7, [&](vector<uint8_t>& b, int& n) {
            actCraft(b, n, rid, 1);
            actConsume(b, n, 1, crafting::kContainerCraftingInput, 28);
            actTake(b, n, 4, 60, 50, 59, 0);
        }));
        CHECK(lastResponseOk());
        CHECK(p.craftGrid[0].count == 0);
        CHECK(p.cursorItem.name == "minecraft:oak_planks" && p.cursorItem.count == 4);
        CHECK(p.pendingCreatedOutput.count == 0);
    }
    {   // the same request without the Consume (a client that leaves the taking to the server) gives the same result
        ClientState& p = fresh();
        put(p, 0, item("oak_log", 1));
        const uint32_t rid = idOf("oak_planks_from_oak_log");
        run(p, request(8, [&](vector<uint8_t>& b, int& n) { actCraft(b, n, rid, 1); actTake(b, n, 4, 60, 50, 59, 0); }));
        CHECK(lastResponseOk() && p.cursorItem.count == 4 && p.craftGrid[0].count == 0);
    }
    {   // repeating a craft with an empty grid gives nothing
        ClientState& p = fresh();
        const uint32_t rid = idOf("oak_planks_from_oak_log");
        run(p, request(9, [&](vector<uint8_t>& b, int& n) { actCraft(b, n, rid, 1); actTake(b, n, 4, 60, 50, 59, 0); }));
        CHECK(!lastResponseOk() && p.cursorItem.count == 0);
    }
    {   // the 3x3 grid slots do not exist while no table is open
        ClientState& p = fresh();
        p.cursorItem = item("diamond", 1);
        run(p, request(10, [&](vector<uint8_t>& b, int& n) {
            writeVarInt(b, 1); writeUByte(b, 1); writeUByte(b, 1);
            slotInfo(b, 59, 0, 1); slotInfo(b, crafting::kContainerCraftingInput, 33, 0); n++;
        }));
        CHECK(!lastResponseOk() && p.cursorItem.count == 1 && gridCount(p) == 0);
    }
    {   // placing into the 2x2 grid works and the item can be taken back out (moves, never copies)
        ClientState& p = fresh();
        p.cursorItem = item("diamond", 4);
        run(p, request(11, [&](vector<uint8_t>& b, int& n) {
            writeVarInt(b, 1); writeUByte(b, 1); writeUByte(b, 4);
            slotInfo(b, 59, 0, 1); slotInfo(b, crafting::kContainerCraftingInput, 29, 0); n++;
        }));
        CHECK(lastResponseOk() && p.craftGrid[1].count == 4 && p.cursorItem.count == 0);
    }
    {   // a crafting table that was broken while the screen was open: the grid is given back, crafting is refused
        ClientState& p = fresh(); openTable(p);
        p.craftTableX = 5; p.craftTableY = 5; p.craftTableZ = 5;        // far away / not a table
        put(p, 0, item("oak_planks", 4));
        run(p, request(12, [&](vector<uint8_t>& b, int& n) { actCraft(b, n, idOf("chest"), 1); }));
        CHECK(!lastResponseOk() && !p.craftTableOpen && gridCount(p) == 0 && countIn(p, "oak_planks") == 4);
    }


    // ---------------------------------------------------------------- stonecutter and smithing table
    {
        ClientState& p = fresh();
        p.craftStation = crafting::kStationStonecutter;
        p.craftTableX = 5; p.craftTableY = 5; p.craftTableZ = 5;
        p.stationSlot[0] = item("stone", 3);
        uint32_t brick = 0;
        for (const crafting::Recipe& r : crafting::recipes()) if (r.station == 2 && r.out == "minecraft:stone_brick_slab" && r.in[0].name == "minecraft:stone") brick = r.netId;
        CHECK(brick != 0);
        // not at the grid: a stonecutter recipe cannot be used from the crafting grid, nor the other way round
        CHECK(!crafting::craftFromGrid(p, brick, 1).ok);
        crafting::CraftResult r = crafting::craftAtStation(p, brick, 2);
        CHECK(r.ok && p.stationSlot[0].count == 1 && p.pendingCreatedOutput.name == "minecraft:stone_brick_slab" && p.pendingCreatedOutput.count == 4);
        CHECK(!crafting::craftAtStation(p, brick, 1).ok);                  // result not taken yet
        // wrong input item: refused, nothing taken
        ClientState& q = fresh(); q.craftStation = crafting::kStationStonecutter;
        q.stationSlot[0] = item("dirt", 5);
        CHECK(!crafting::craftAtStation(q, brick, 1).ok && q.stationSlot[0].count == 5);
        // more crafts than items: refused
        ClientState& t = fresh(); t.craftStation = crafting::kStationStonecutter;
        t.stationSlot[0] = item("stone", 1);
        CHECK(!crafting::craftAtStation(t, brick, 2).ok && t.stationSlot[0].count == 1);
        // closing gives the item back
        crafting::returnItems(t, false);
        CHECK(t.craftStation == 0 && countIn(t, "stone") == 1);
        // slot mapping: slot 3 is the input, the hotbar's slot 3 is not
        ClientState& u = fresh(); u.craftStation = crafting::kStationStonecutter;
        CHECK(crafting::stationIndexFor(u, 53, 3) == 0 && crafting::stationIndexFor(u, 28, 3) == -1 && crafting::stationIndexFor(u, 29, 3) == -1);
    }
    {
        ClientState& p = fresh(); p.craftStation = crafting::kStationSmithing;
        uint32_t helmet = 0;
        for (const crafting::Recipe& r : crafting::recipes()) if (r.station == 3 && r.out == "minecraft:netherite_helmet") helmet = r.netId;
        CHECK(helmet != 0);
        p.stationSlot[2] = item("netherite_upgrade_smithing_template", 1);
        p.stationSlot[0] = item("diamond_helmet", 1, 0, "ENCHANTS");
        p.stationSlot[1] = item("netherite_ingot", 1);
        crafting::CraftResult r = crafting::craftAtStation(p, helmet, 1);
        CHECK(r.ok && p.pendingCreatedOutput.name == "minecraft:netherite_helmet" && p.pendingCreatedOutput.nbt == "ENCHANTS");
        CHECK(p.stationSlot[0].count == 0 && p.stationSlot[1].count == 0 && p.stationSlot[2].count == 0);
        // missing ingot: nothing is taken
        ClientState& q = fresh(); q.craftStation = crafting::kStationSmithing;
        q.stationSlot[2] = item("netherite_upgrade_smithing_template", 1); q.stationSlot[0] = item("diamond_helmet", 1);
        CHECK(!crafting::craftAtStation(q, helmet, 1).ok && q.stationSlot[0].count == 1 && q.stationSlot[2].count == 1);
        // wrong piece (boots for the helmet recipe)
        ClientState& t = fresh(); t.craftStation = crafting::kStationSmithing;
        t.stationSlot[2] = item("netherite_upgrade_smithing_template", 1); t.stationSlot[0] = item("diamond_boots", 1); t.stationSlot[1] = item("netherite_ingot", 1);
        CHECK(!crafting::craftAtStation(t, helmet, 1).ok);
        CHECK(crafting::stationIndexFor(t, 3, 51) == 0 && crafting::stationIndexFor(t, 0, 52) == 1 && crafting::stationIndexFor(t, 0, 53) == 2 && crafting::stationIndexFor(t, 28, 52) == 1 - 2);
    }
    {   // a request: stonecutter craft + Consume of the input + Take of the result
        ClientState& p = fresh(); p.craftStation = crafting::kStationStonecutter;
        p.craftTableX = 5; p.craftTableY = 5; p.craftTableZ = 5;
        p.stationSlot[0] = item("cobblestone", 2);
        uint32_t id = 0;
        for (const crafting::Recipe& r : crafting::recipes()) if (r.station == 2 && r.out == "minecraft:stone_stairs" && r.in[0].name == "minecraft:cobblestone") id = r.netId;
        run(p, request(20, [&](vector<uint8_t>& b, int& n) { actCraft(b, n, id, 1); actConsume(b, n, 1, 53, 3); actTake(b, n, 1, 60, 50, 59, 0); }));
        // the table is far away in this test, so the screen closes and the request is refused, items come back
        CHECK(!lastResponseOk() && p.craftStation == 0 && countIn(p, "cobblestone") == 2);
    }

    // ---------------------------------------------------------------- the packet
    {
        ClientState& p = fresh();
        sendCraftingData(-1, sockaddr_in{}, p);
        CHECK(g_sent.size() == 1 && g_sent[0][0] == 52 && g_sent[0].size() > 20000);
        loadConfig("/nonexistent");
    }

    if (failures == 0) printf("crafting tests passed\n");
    return failures != 0;
}
