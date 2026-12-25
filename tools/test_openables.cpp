// Doors, trapdoors, fence gates, levers and buttons: clicks through handleItemUse(), lobby protection, button timers,
// collision, sounds, water, dimensions and saving. No network.
#include "../Config/Config.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Packets/PlayerActionPacket.h"
#include "../LBBNet/World/Gravity.h"
#include "../LBBNet/World/BlockCollision.h"
#include "../LBBNet/World/BlockSchema.h"
#include "../LBBNet/World/BlockUpgrade.h"
#include "../LBBNet/World/Dimension.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/Liquids.h"
#include "../LBBNet/World/Openables.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace std;
namespace fs = std::filesystem;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static map<int64_t, float> g_itemY;
struct Sound { string name; float pitch; };
static vector<Sound> g_sounds;
static vector<int> g_updateY;                          // heights of the UpdateBlock packets
static float readF(const vector<uint8_t>& p, size_t o) { float f; memcpy(&f, &p[o], 4); return f; }
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>& pk) {
    size_t o = 0;
    const uint32_t id = readVarInt(pk, o);
    if (id == 21) {
        readZigZag32(pk, o);
        g_updateY.push_back(readZigZag32(pk, o));
    } else if (id == 86) {
        const uint32_t n = readVarInt(pk, o);
        const string name(pk.begin() + long(o), pk.begin() + long(o + n));
        o += n;
        for (int i = 0; i < 3; i++) readZigZag32(pk, o);
        g_sounds.push_back({name, readF(pk, o + 4)});
    } else if (id == 18) {
        const int64_t rid = int64_t(readVarInt64(pk, o));
        g_itemY[rid] = readF(pk, o + 1 + 4);
    } else if (id == 15) {
        readZigZag64(pk, o);
        const int64_t rid = int64_t(readVarInt64(pk, o));
        g_itemY[rid] = readF(pk, pk.size() - 2 - 12 - 12 + 4);
    }
}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

typedef map<string, string> Want;
// A block with the given states ("1", "3" or a string), the rest at their first value.
static int32_t stateHash(const string& name, const Want& want) {
    for (size_t r = 0; r < kBlockSchemaRowCount; r++) {
        const string row = kBlockSchemaRows[r];
        if (row.compare(0, name.size() + 1, name + "|") != 0) continue;
        BlockDesc b;
        b.name = name;
        for (size_t p = name.size() + 1; p < row.size();) {
            size_t end = row.find(';', p);
            if (end == string::npos) end = row.size();
            const size_t eq = row.find('=', p);
            const string key = row.substr(p, eq - p), first = row.substr(eq + 1, min(row.find(',', eq), end) - eq - 1);
            Tag t;
            t.type = first[0] == 'b' ? 1 : first[0] == 'i' ? 3 : 8;
            const auto w = want.find(key);
            const string v = w == want.end() ? first.substr(1) : w->second;
            if (t.type == 8) t.s = v; else t.i = stoll(v);
            b.states[key] = t;
            p = end + 1;
        }
        return blockDescHash(b);
    }
    printf("FAIL no such block %s\n", name.c_str());
    failures++;
    return 0;
}
static void put(int x, int y, int z, const string& name, const Want& want = {}) { recordBlockEdit(x, y, z, name, stateHash(name, want)); }
static string get(int x, int y, int z, const char* key) {
    BlockDesc b;
    if (!decodeBlockHash(trueBlockAt(x, y, z), trueBlockHashAt(x, y, z), b) || !b.states.count(key)) return "?";
    return b.states[key].type == 8 ? b.states[key].s : to_string(b.states[key].i);
}
static void door(int x, int z, const string& name, const Want& lower = {}, const Want& upper = {}) {
    Want l = lower, u = upper;
    l["upper_block_bit"] = "0";
    u["upper_block_bit"] = "1";
    put(x, 4, z, name, l);
    put(x, 5, z, name, u);
}

static void click(ClientState& p, int x, int y, int z, uint8_t trigger = 1) {
    ItemUseTx tx;
    tx.actionType = 0; tx.trigger = trigger; tx.bx = x; tx.by = y; tx.bz = z; tx.face = 1; tx.hotbarSlot = 0;
    tx.clickX = 0.5f; tx.clickY = 1; tx.clickZ = 0.5f;
    handleItemUse(-1, sockaddr_in{}, p, tx);
}
// Stands next to the block, then clicks it.
static void use(ClientState& p, int x, int y, int z) {
    p.posX = float(x) - 1.5f; p.posY = 5.62f; p.posZ = float(z) + 0.5f;
    click(p, x, y, z);
}
static void ticks(int n) { for (int i = 0; i < n; i++) openables::tick(); }
static void config(const fs::path& dir, const char* line) {
    ofstream(dir / "t.properties", ios::trunc) << line << "\n";
    loadConfig((dir / "t.properties").string());
}
static void hold(ClientState& p, const char* name, int n) {
    p.mainInventory[0] = {};
    p.mainInventory[0].name = name;
    p.mainInventory[0].count = uint16_t(n);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_openables_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const string world = dir.string();
    config(dir, "lobby-protection=true");
    loadBlockEdits(world);
    liquid::load(world);
    openables::load(world);                              // no file yet
    CHECK(openables::pendingReleases() == 0);

    ClientState p{};
    p.spawned = true; p.entityId = 2; p.isOperator = true; p.gameMode = gm::Survival;
    for (int x = -2; x < 40; x++) for (int z = -2; z < 6; z++) p.sentChunks.insert({x, z});
    g_clients = {&p};

    // Reverse lookup: every state of every block of these kinds round-trips.
    size_t blocks = 0, states = 0;
    for (size_t r = 0; r < kBlockSchemaRowCount; r++) {
        const string row = kBlockSchemaRows[r], name = row.substr(0, row.find('|'));
        if (openables::kindOf(name) == openables::Kind::None) continue;
        vector<pair<string, vector<string>>> keys;
        for (size_t at = name.size() + 1; at < row.size();) {
            size_t end = row.find(';', at);
            if (end == string::npos) end = row.size();
            const size_t eq = row.find('=', at);
            vector<string> values;
            for (size_t v = eq + 1; v < end;) {
                const size_t c = min(row.find(',', v), end);
                values.push_back(row.substr(v + 1, c - v - 1));
                v = c + 1;
            }
            keys.push_back({row.substr(at, eq - at), values});
            at = end + 1;
        }
        size_t total = 1;
        for (const auto& k : keys) total *= k.second.size();
        for (size_t n = 0; n < total; n++, states++) {
            Want w;
            size_t rest = n;
            for (const auto& k : keys) { w[k.first] = k.second[rest % k.second.size()]; rest /= k.second.size(); }
            const int32_t hash = stateHash(name, w);
            BlockDesc b;
            CHECK(decodeBlockHash(name, hash, b) && blockDescHash(b) == hash);
        }
        blocks++;
    }
    printf("reverse lookup: %zu states of %zu blocks\n", states, blocks);
    BlockDesc none;
    CHECK(!decodeBlockHash("minecraft:oak_door", 12345, none) && !decodeBlockHash("mymod:door", 1, none));

    // Doors: either half moves both; hinge and direction survive.
    door(10, 0, "minecraft:wooden_door", {{"minecraft:cardinal_direction", "west"}}, {{"door_hinge_bit", "1"}});
    for (int y : {4, 5, 4, 5}) {
        const bool was = get(10, 4, 0, "open_bit") == "1";
        g_sounds.clear();
        use(p, 10, y, 0);
        for (int h : {4, 5}) {
            CHECK(get(10, h, 0, "open_bit") == (was ? "0" : "1"));
            CHECK(get(10, h, 0, "minecraft:cardinal_direction") == "west" && get(10, h, 0, "door_hinge_bit") == "1");
        }
        CHECK(g_sounds.size() == 1 && g_sounds[0].name == (was ? "close.wooden_door" : "open.wooden_door"));
        CHECK(g_sounds.size() == 1 && g_sounds[0].pitch >= 0.9f && g_sounds[0].pitch <= 1.0f);
    }
    // A stale upper half follows the lower one, for collision and on the next click.
    door(12, 0, "minecraft:spruce_door", {{"open_bit", "1"}}, {{"open_bit", "0"}});
    CHECK(collisionTopAt(12, 4, 0) == 0.0f && collisionTopAt(12, 5, 0) == 0.0f);
    use(p, 12, 5, 0);
    CHECK(get(12, 4, 0, "open_bit") == "0" && get(12, 5, 0, "open_bit") == "0");
    CHECK(collisionTopAt(12, 4, 0) == 1.0f && collisionTopAt(12, 5, 0) == 1.0f);
    // Lone half, copper, iron.
    put(14, 4, 0, "minecraft:waxed_oxidized_copper_door");
    g_sounds.clear();
    use(p, 14, 4, 0);
    CHECK(get(14, 4, 0, "open_bit") == "1" && trueBlockAt(14, 5, 0) == "minecraft:air");
    CHECK(g_sounds.size() == 1 && g_sounds[0].name == "open_door.copper");
    door(16, 0, "minecraft:iron_door");
    put(17, 4, 0, "minecraft:iron_trapdoor");
    const int32_t ironDoor = trueBlockHashAt(16, 4, 0), ironTrap = trueBlockHashAt(17, 4, 0);
    use(p, 16, 4, 0);
    use(p, 17, 4, 0);
    CHECK(trueBlockHashAt(16, 4, 0) == ironDoor && trueBlockHashAt(17, 4, 0) == ironTrap);

    // Trapdoors and levers: twice is back where it started.
    int x = 20;
    for (const char* name : {"minecraft:trapdoor", "minecraft:crimson_trapdoor", "minecraft:copper_trapdoor", "minecraft:lever"}) {
        put(x, 4, 0, name);
        const int32_t before = trueBlockHashAt(x, 4, 0);
        use(p, x, 4, 0);
        CHECK(get(x, 4, 0, "open_bit") == "1");
        use(p, x, 4, 0);
        CHECK(trueBlockHashAt(x, 4, 0) == before);
        x += 2;
    }
    g_sounds.clear();
    use(p, 26, 4, 0);
    use(p, 26, 4, 0);
    CHECK(g_sounds.size() == 2 && g_sounds[0].name == "random.lever_click" && g_sounds[0].pitch == 0.6f && g_sounds[1].pitch == 0.5f);

    // Gates open away from the player, from both sides; closing keeps direction and in_wall_bit.
    for (const float yaw : {0.0f, 180.0f, -180.0f, 540.0f}) {
        put(30, 4, 0, "minecraft:fence_gate", {{"minecraft:cardinal_direction", "south"}, {"in_wall_bit", "1"}});
        p.yaw = yaw;                                    // 0 looks south, 180 north
        use(p, 30, 4, 0);
        const string facing = get(30, 4, 0, "minecraft:cardinal_direction");
        CHECK(facing == (yaw == 0.0f ? "south" : "north"));
        p.yaw = yaw + 180.0f;
        use(p, 30, 4, 0);
        CHECK(get(30, 4, 0, "open_bit") == "0" && get(30, 4, 0, "minecraft:cardinal_direction") == facing);
        CHECK(get(30, 4, 0, "in_wall_bit") == "1");
    }
    p.yaw = 0;

    // Buttons: 20 ticks for stone, 30 for wood; a second press does not restart the timer or place anything.
    for (const auto& [name, delay] : vector<pair<string, int>>{{"minecraft:stone_button", 20}, {"minecraft:polished_blackstone_button", 20},
                                                              {"minecraft:wooden_button", 30}, {"minecraft:warped_button", 30}}) {
        put(40, 4, 0, name);
        hold(p, "minecraft:stone", 5);
        g_sounds.clear();
        use(p, 40, 4, 0);
        CHECK(get(40, 4, 0, "button_pressed_bit") == "1" && openables::pendingReleases() == 1);
        ticks(10);
        use(p, 40, 4, 0);
        CHECK(p.mainInventory[0].count == 5 && trueBlockAt(40, 5, 0) == "minecraft:air" && g_sounds.size() == 1);
        ticks(delay - 11);
        CHECK(get(40, 4, 0, "button_pressed_bit") == "1");
        ticks(1);
        CHECK(get(40, 4, 0, "button_pressed_bit") == "0" && openables::pendingReleases() == 0 && g_sounds.size() == 2);
        CHECK(g_sounds.size() == 2 && g_sounds[0].pitch == 0.6f && g_sounds[1].pitch == 0.5f);
        hold(p, "", 0);
    }
    CHECK(openables::soundName("minecraft:warped_button", true) == "click_on.nether_wood_button");
    CHECK(openables::soundName("minecraft:stone_button", false) == "random.stone_click");
    CHECK(openables::soundName("minecraft:cherry_fence_gate", false) == "close.cherry_wood_fence_gate");
    CHECK(openables::soundName("minecraft:bamboo_trapdoor", true) == "open.bamboo_wood_trapdoor");
    CHECK(openables::soundName("minecraft:exposed_copper_trapdoor", false) == "close_trapdoor.copper");
    CHECK(openables::soundName("minecraft:pale_oak_door", true) == "open.wooden_door");

    // Broken or replaced before the release: nothing comes back. Pressed without a timer: released after a use.
    put(42, 4, 0, "minecraft:stone_button");
    use(p, 42, 4, 0);
    recordBlockEdit(42, 4, 0, "minecraft:air");
    ticks(25);
    CHECK(trueBlockAt(42, 4, 0) == "minecraft:air" && openables::pendingReleases() == 0);
    put(44, 4, 0, "minecraft:stone_button", {{"button_pressed_bit", "1"}});
    use(p, 44, 4, 0);
    CHECK(openables::pendingReleases() == 1);
    ticks(20);
    CHECK(get(44, 4, 0, "button_pressed_bit") == "0");

    // Who may: sneaking with a block places it; sneaking empty-handed uses; the rest change nothing.
    put(50, 4, 0, "minecraft:lever");
    const auto on = [&] { return get(50, 4, 0, "open_bit") == "1"; };
    p.isSneaking = true;
    hold(p, "minecraft:stone", 2);
    use(p, 50, 4, 0);
    CHECK(!on() && trueBlockAt(50, 5, 0) == "minecraft:stone" && p.mainInventory[0].count == 1);
    hold(p, "", 0);
    use(p, 50, 4, 0);
    CHECK(on());
    p.isSneaking = false;
    const int32_t lever = trueBlockHashAt(50, 4, 0);
    p.gameMode = gm::Spectator; use(p, 50, 4, 0); p.gameMode = gm::Survival;
    p.vit.dead = true; use(p, 50, 4, 0); p.vit.dead = false;
    p.posX = 0; p.posZ = 0; click(p, 50, 4, 0);
    p.posX = 48.5f; p.posZ = 0.5f; click(p, 50, 4, 0, 2);
    CHECK(trueBlockHashAt(50, 4, 0) == lever);
    p.gameMode = gm::Creative; use(p, 50, 4, 0); CHECK(!on());
    p.gameMode = gm::Adventure; use(p, 50, 4, 0); CHECK(on());
    p.gameMode = gm::Survival;

    // Lobby protection: a visitor is refused and gets both halves back; off, everyone may.
    p.isOperator = false;
    const int32_t lower = trueBlockHashAt(10, 4, 0);
    hold(p, "minecraft:stone", 3);
    g_updateY.clear();
    g_sounds.clear();
    use(p, 10, 4, 0);
    CHECK(trueBlockHashAt(10, 4, 0) == lower && p.mainInventory[0].count == 3 && g_sounds.empty());
    CHECK(count(g_updateY.begin(), g_updateY.end(), 4) >= 1 && count(g_updateY.begin(), g_updateY.end(), 5) >= 2);
    hold(p, "", 0);
    use(p, 50, 4, 0);
    CHECK(on());
    config(dir, "lobby-protection=false");
    use(p, 50, 4, 0);
    CHECK(!on());
    config(dir, "lobby-protection=true");
    p.isOperator = true;

    // Collision heights.
    put(60, 4, 0, "minecraft:trapdoor");
    CHECK(collisionTopAt(60, 4, 0) == 0.1875f);
    put(60, 4, 0, "minecraft:trapdoor", {{"upside_down_bit", "1"}});
    CHECK(collisionTopAt(60, 4, 0) == 1.0f);
    put(60, 4, 0, "minecraft:trapdoor", {{"open_bit", "1"}});
    CHECK(collisionTopAt(60, 4, 0) == 0.0f);
    put(62, 4, 0, "minecraft:fence_gate");
    CHECK(collisionTopAt(62, 4, 0) == 1.5f);
    put(64, 4, 0, "minecraft:fence_gate", {{"open_bit", "1"}});
    CHECK(collisionTopAt(64, 4, 0) == 0.0f);
    recordBlockEdit(66, 4, 0, "minecraft:oak_door", 12345);       // a state nobody knows: solid, not a crash
    CHECK(collisionTopAt(66, 4, 0) == 1.0f);
    use(p, 66, 4, 0);
    CHECK(trueBlockHashAt(66, 4, 0) == 12345);
    // Items rest on a shut gate and fall through an open one.
    for (const auto& [gx, rest] : vector<pair<int, float>>{{62, 5.5f}, {64, 4.0f}}) {
        g_itemY.clear();
        ClientState::ItemStackSlot dirt; dirt.name = "minecraft:dirt"; dirt.count = 1;
        p.posX = 0; p.posZ = 0;
        spawnDroppedItem(dirt, float(gx) + 0.5f, 7, 0.5f, 0, 0, 0, 100000);
        for (int i = 0; i < 200; i++) tickItemEntities();
        CHECK(!g_itemY.empty() && fabs(g_itemY.rbegin()->second - rest) < 0.2f);
    }

    // A waterlogged oak trapdoor keeps its water.
    CHECK(liquid::isWaterloggable("minecraft:trapdoor"));
    put(70, 4, 0, "minecraft:trapdoor");
    CHECK(liquid::place(liquid::Kind::Water, 70, 4, 0));
    CHECK(liquid::cellAt(70, 4, 0).inLayer1);
    use(p, 70, 4, 0);
    CHECK(get(70, 4, 0, "open_bit") == "1" && liquid::cellAt(70, 4, 0).inLayer1 && liquid::cellAt(70, 4, 0).fluid.source());

    // Nether and End: released in their own dimension.
    for (int d : {kNether, kEnd}) {
        {
            DimensionScope scope(d);
            p.dimension = d;
            put(80, 4, 0, "minecraft:stone_button");
            use(p, 80, 4, 0);
            CHECK(get(80, 4, 0, "button_pressed_bit") == "1");
        }
        ticks(20);
        DimensionScope scope(d);
        CHECK(get(80, 4, 0, "button_pressed_bit") == "0");
    }
    p.dimension = kOverworld;

    // Restart: the states and the pending release come back with the ticks that were left.
    put(90, 4, 0, "minecraft:stone_button");
    use(p, 90, 4, 0);
    ticks(5);
    const int32_t doorBefore = trueBlockHashAt(10, 4, 0), pressed = trueBlockHashAt(90, 4, 0);
    openables::save();
    CHECK(fs::exists(dir / "button_ticks.nbt"));
    loadBlockEdits(world);
    openables::load(world);
    CHECK(trueBlockHashAt(10, 4, 0) == doorBefore && trueBlockHashAt(90, 4, 0) == pressed && openables::pendingReleases() == 1);
    ticks(14);
    CHECK(get(90, 4, 0, "button_pressed_bit") == "1");
    ticks(1);
    CHECK(get(90, 4, 0, "button_pressed_bit") == "0");
    openables::save();
    CHECK(!fs::exists(dir / "button_ticks.nbt"));
    ofstream(dir / "button_ticks.nbt", ios::binary) << "not nbt at all";
    openables::load(world);
    CHECK(openables::pendingReleases() == 0);

    // Placing doors, breaking either half, losing a support, sand on a trapdoor.
    {
        config(dir, "lobby-protection=false");
        p.dimension = kOverworld; p.yaw = 0; p.isSneaking = false;
        const auto place = [&](const char* item, int x, int y, int z, uint8_t face) {
            hold(p, item, 1);
            p.posX = float(x) - 1.5f; p.posY = 5.62f; p.posZ = float(z) + 0.5f;
            ItemUseTx tx;
            tx.actionType = 0; tx.trigger = 1; tx.bx = x; tx.by = y; tx.bz = z; tx.face = face; tx.hotbarSlot = 0;
            tx.clickX = tx.clickY = tx.clickZ = 0.5f;
            handleItemUse(-1, sockaddr_in{}, p, tx);
        };
        const auto settle = [&]() { for (int i = 0; i < 60; i++) tickFallingBlocks(); };

        for (const char* item : {"minecraft:wooden_door", "minecraft:iron_door"}) {
            put(120, 3, 0, "minecraft:stone");
            place(item, 120, 3, 0, 1);
            CHECK(trueBlockAt(120, 4, 0) == item && trueBlockAt(120, 5, 0) == item);
            CHECK(get(120, 4, 0, "upper_block_bit") == "0" && get(120, 5, 0, "upper_block_bit") == "1");
            CHECK(get(120, 4, 0, "minecraft:cardinal_direction") == "west");
            CHECK(p.mainInventory[0].count == 0);
            for (int half : {4, 5}) {
                if (half == 5) place(item, 120, 3, 0, 1);
                p.gameMode = gm::Creative;
                applyBlockAction(p, 0, 120, half, 0, 1);
                p.gameMode = gm::Survival;
                CHECK(trueBlockAt(120, 4, 0) == "minecraft:air" && trueBlockAt(120, 5, 0) == "minecraft:air");
            }
        }
        // No room for the upper half: nothing is placed and the item stays.
        put(122, 3, 0, "minecraft:stone"); put(122, 5, 0, "minecraft:stone");
        place("minecraft:wooden_door", 122, 3, 0, 1);
        CHECK(trueBlockAt(122, 4, 0) == "minecraft:air" && p.mainInventory[0].count == 1);

        for (const char* item : {"minecraft:lever", "minecraft:stone_button"}) {
            for (uint8_t face : {1, 4}) {                  // on a floor, on a wall
                const int sx = 130, sy = 4, sz = 0;
                put(sx, sy, sz, "minecraft:stone");
                const int ax = face == 4 ? sx - 1 : sx, ay = face == 1 ? sy + 1 : sy;
                put(ax, ay, sz, "minecraft:air");
                place(item, sx, sy, sz, face);
                settle();
                CHECK(trueBlockAt(ax, ay, sz) == item);
                recordBlockEdit(sx, sy, sz, "minecraft:air");
                settle();
                CHECK(trueBlockAt(ax, ay, sz) == "minecraft:air");
            }
        }

        put(140, 2, 0, "minecraft:stone");
        put(140, 3, 0, "minecraft:air");
        put(140, 4, 0, "minecraft:trapdoor");
        put(140, 5, 0, "minecraft:sand");
        settle();
        CHECK(trueBlockAt(140, 5, 0) == "minecraft:sand");
        use(p, 140, 4, 0);
        settle();
        CHECK(trueBlockAt(140, 5, 0) == "minecraft:air" && trueBlockAt(140, 3, 0) == "minecraft:sand");
        // Solid right under the open trapdoor: the sand must not replace it.
        put(142, 3, 0, "minecraft:stone");
        put(142, 4, 0, "minecraft:trapdoor");
        put(142, 5, 0, "minecraft:sand");
        settle();
        use(p, 142, 4, 0);
        settle();
        CHECK(trueBlockAt(142, 4, 0) == "minecraft:trapdoor" && trueBlockAt(142, 5, 0) == "minecraft:air");
    }

    fs::remove_all(dir);
    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("openable tests passed\n");
    return 0;
}
