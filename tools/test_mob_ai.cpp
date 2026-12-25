// Mob paths, deaths and drops, natural spawning, and the server's own mob tick, on the flat terrain plus test blocks.
#include "../LBBNet/World/MobPath.h"
#include "../LBBNet/World/MobRules.h"
#include "../LBBNet/World/Openables.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/ExperienceOrbs.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Server/Protection.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace std;
using mobs::Mob;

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

static mt19937 rng(7);
static void put(int x, int y, int z, const char* name) { recordBlockEdit(x, y, z, name); }
typedef BlockStateValue V;
static void stair(int x, int y, int z, int dir) {
    const char* n = "minecraft:oak_stairs";
    recordBlockEdit(x, y, z, n, computeBlockHash(n, {{"upside_down_bit", V::ofByte(0)}, {"weirdo_direction", V::ofInt(dir)},
                                                     {"minecraft:corner", V::ofString("none")}}));
}
static void door(int x, int z, const char* n) {
    for (int upper = 0; upper < 2; upper++)
        recordBlockEdit(x, 4 + upper, z, n, computeBlockHash(n, {{"minecraft:cardinal_direction", V::ofString("east")},
            {"door_hinge_bit", V::ofByte(0)}, {"open_bit", V::ofByte(0)}, {"upper_block_bit", V::ofByte(int8_t(upper))}}));
}
// Follows a fresh path for up to `ticks` ticks; true when the mob arrives.
static bool walk(Mob& m, Mob::Point to, int ticks = 600) {
    const mobs::MobWorld w = mobs::realWorld(true);
    const auto r = mobs::findPath(w, m.type, {m.x, m.y, m.z}, to, 400, 48);
    if (!r.reached) return false;
    m.path = r.points; m.pathAt = 0;
    for (int i = 0; i < ticks && !m.path.empty(); i++) mobs::step(m, w, rng, false);
    return hypot(m.x - to.x, m.z - to.z) < 0.6f && fabs(m.y - to.y) < 0.6f;
}
static Mob at(float x, float y, float z, const char* type = "minecraft:pig") {
    Mob m; m.id = 1; m.type = type; m.x = x; m.y = y; m.z = z; m.onGround = true; return m;
}

int main() {
    g_cfg.naturalSpawning = false;
    // Around a wall two high.
    for (int z = -3; z <= 3; z++) { put(3, 4, z, "minecraft:stone"); put(3, 5, z, "minecraft:stone"); }
    Mob m = at(0.5f, 4, 0.5f);
    CHECK(walk(m, {6.5f, 4, 0.5f}));

    // Up three stairs onto a platform (stairs face +x), for a pig and a chicken, without being stuck.
    for (const char* type : {"minecraft:pig", "minecraft:chicken", "minecraft:cow"}) {
        for (int i = 0; i < 3; i++)
            for (int z = 20; z <= 22; z++) { stair(2 + i, 4 + i, z, 0); if (i) put(2 + i, 3 + i, z, "minecraft:stone"); }
        for (int x = 5; x <= 8; x++) for (int z = 20; z <= 22; z++) put(x, 6, z, "minecraft:stone");
        m = at(0.5f, 4, 21.5f, type);
        CHECK(walk(m, {7.5f, 7, 21.5f}));
    }
    CHECK(mobs::stairDirection("minecraft:oak_stairs", trueBlockHashAt(2, 4, 21)) == 0);

    // A wall with a doorway: a wooden door is walked through, an iron door is not.
    for (int variant = 0; variant < 2; variant++) {
        const int base = 40 + variant * 20;
        for (int z = base - 8; z <= base + 8; z++) for (int y = 4; y <= 6; y++) put(3, y, z, "minecraft:stone");
        door(3, base, variant ? "minecraft:iron_door" : "minecraft:wooden_door");
        m = at(0.5f, 4, float(base) + 0.5f);
        const auto r = mobs::findPath(mobs::realWorld(true), m.type, {m.x, m.y, m.z}, {6.5f, 4, float(base) + 0.5f}, 150, 16);
        CHECK(r.reached == (variant == 0));
        CHECK(r.examined <= 150);
        if (!variant) {
            CHECK(walk(m, {6.5f, 4, float(base) + 0.5f}));
            CHECK(!mobs::findPath(mobs::realWorld(false), "minecraft:pig", {0.5f, 4, 40.5f}, {6.5f, 4, 40.5f}, 150, 16).reached);
        }
    }

    // A door a player really opened is a way through, also without mob-open-doors; shut again it is not.
    {
        ClientState opener{};
        for (int z = 72; z <= 88; z++) for (int y = 4; y <= 6; y++) put(3, y, z, "minecraft:stone");
        door(3, 80, "minecraft:wooden_door");
        const auto way = [] { return mobs::findPath(mobs::realWorld(false), "minecraft:pig", {0.5f, 4, 80.5f}, {6.5f, 4, 80.5f}, 150, 16).reached; };
        CHECK(!way());
        CHECK(openables::use(opener, 3, 5, 80));
        CHECK(way());
        CHECK(openables::use(opener, 3, 4, 80));
        CHECK(!way());
    }

    // No way, limits, unusable numbers.
    CHECK(!mobs::findPath(mobs::realWorld(), "minecraft:pig", {0.5f, 4, 0.5f}, {500, 4, 0.5f}, 400, 48).reached);
    CHECK(mobs::findPath(mobs::realWorld(), "minecraft:pig", {0.5f, 4, 0.5f}, {NAN, 4, 0}, 400, 48).points.empty());
    CHECK(mobs::findPath(mobs::realWorld(), "minecraft:pig", {0.5f, 4, 80.5f}, {40.5f, 4, 80.5f}, 400, 10).points.size() <= 11);
    const auto t0 = chrono::steady_clock::now();
    for (int i = 0; i < 100; i++) mobs::findPath(mobs::realWorld(), "minecraft:pig", {0.5f, 4, 100.5f}, {0.5f, 40, 100.5f}, 400, 48);
    printf("worst-case search: %.2f ms\n", chrono::duration<double, milli>(chrono::steady_clock::now() - t0).count() / 100);

    // Loot and experience.
    for (int i = 0; i < 200; i++) {
        for (const auto& d : mobs::lootFor("minecraft:cow", 0, false, rng))
            CHECK((d.item == "minecraft:leather" && d.count <= 2) || (d.item == "minecraft:beef" && d.count >= 1 && d.count <= 3));
        CHECK(mobs::lootFor("minecraft:pig", 0, true, rng).at(0).item == "minecraft:cooked_porkchop");
        const int xp = mobs::experienceFor("minecraft:sheep", rng);
        CHECK(xp >= 1 && xp <= 3);
    }
    CHECK(mobs::lootFor("minecraft:unknown", 0, false, rng).empty());

    // The visitor rule.
    ClientState visitor{};
    CHECK(!protect::allowed(visitor, protect::Action::HurtMob));
    g_cfg.visitorsCanHurtMobs = 1;
    CHECK(protect::allowed(visitor, protect::Action::HurtMob) && !protect::allowed(visitor, protect::Action::BreakBlock));
    CHECK(protect::enabledAbilities(visitor) & gm::kAttackMobs);
    g_cfg.visitorsCanHurtMobs = 0; g_cfg.lobbyProtection = false;
    CHECK(!protect::allowed(visitor, protect::Action::HurtMob));
    g_cfg.visitorsCanHurtMobs = -1; g_cfg.lobbyProtection = true;

    // The real server tick with one player: a player kill drops items and experience; goto walks there.
    ClientState p{};
    p.spawned = true; p.entityId = 2; p.posX = 0.5f; p.posY = 5.62f; p.posZ = 120.5f; p.isOperator = true;
    for (int x = -6; x <= 6; x++) for (int z = 0; z <= 14; z++) p.sentChunks.insert({x, z});
    g_clients = {&p};
    int64_t id = mobs::spawn("cow", 0, 1.5f, 4, 120.5f, 0, 50);
    const uint64_t items = droppedItemsRevision();
    const size_t orbsBefore = orbs::count();
    for (int hit = 0; hit < 40 && mobs::find(id) && mobs::find(id)->deadTicks == 0; hit++) {
        p.posX = mobs::find(id)->x; p.posZ = mobs::find(id)->z - 1;
        CHECK(mobs::playerAttack(p, uint64_t(id)));
        for (int i = 0; i < 12; i++) mobs::tick();
    }
    for (int i = 0; i < 40; i++) mobs::tick();
    CHECK(!mobs::find(id));
    CHECK(droppedItemsRevision() > items && orbs::count() > orbsBefore);

    id = mobs::spawn("pig", 0, 0.5f, 4, 140.5f, 0, 50);
    mobs::find(id)->hasGoal = true;
    mobs::find(id)->goal = {10.5f, 4, 140.5f};
    for (int i = 0; i < 300 && mobs::find(id) && mobs::find(id)->hasGoal; i++) mobs::tick();   // then it may wander off
    CHECK(mobs::find(id) && hypot(mobs::find(id)->x - 10.5f, mobs::find(id)->z - 140.5f) < 1.0f && !mobs::find(id)->hasGoal);
    mobs::removeAll();

    // Natural spawning: daylight on grass near a player, within the caps, never close to the player.
    g_cfg.naturalSpawning = true;
    g_cfg.naturalMobCap = 5;
    p.posX = 0.5f; p.posZ = 120.5f;
    for (int i = 0; i < 4000; i++) mobs::tick();
    CHECK(!mobs::all().empty() && mobs::all().size() <= 5);
    for (const auto& [mid, mob] : mobs::all()) CHECK(mob.natural);
    mobs::removeAll();
    g_cfg.naturalSpawning = false;
    for (int i = 0; i < 400; i++) mobs::tick();
    CHECK(mobs::all().empty());

    // Spawn rules on their own: ground, biome, light.
    mobs::SpawnWorld s;
    s.w = mobs::realWorld();
    s.block = [](int32_t x, int32_t y, int32_t z) { return trueBlockAt(x, y, z); };
    s.biome = [](int32_t, int32_t, int32_t) { return 1; };
    s.scanTop = [](int32_t, int32_t) { return 40; };
    CHECK(mobs::canSpawnOn(s, "minecraft:pig", 200, 3, 200));
    s.dayTime = 18000;
    CHECK(!mobs::canSpawnOn(s, "minecraft:pig", 200, 3, 200));       // night
    put(202, 4, 200, "minecraft:torch");
    CHECK(mobs::canSpawnOn(s, "minecraft:pig", 200, 3, 200));        // torch light
    s.dayTime = 6000;
    put(300, 3, 300, "minecraft:stone");
    CHECK(!mobs::canSpawnOn(s, "minecraft:pig", 300, 3, 300));
    s.biome = [](int32_t, int32_t, int32_t) { return 2; };           // desert
    CHECK(!mobs::canSpawnOn(s, "minecraft:pig", 400, 3, 400));

    // Despawning: only natural mobs.
    Mob d = at(0, 4, 0);
    CHECK(!mobs::shouldDespawn(d, -1, false, 96, rng));
    d.natural = true;
    int seconds = 0;
    while (!mobs::shouldDespawn(d, 200, true, 96, rng) && ++seconds < 100) {}
    CHECK(seconds < 10);

    if (failures) return 1;
    printf("mob ai tests passed\n");
    return 0;
}
