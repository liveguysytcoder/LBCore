// Mob movement (World/MobPhysics.h) on real blocks: the server's flat terrain plus blocks placed by the test.
#include "../LBBNet/World/MobPhysics.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace std;
using mobs::Mob;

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

static mt19937 rng(12345);
static void put(int x, int y, int z, const char* name) { recordBlockEdit(x, y, z, name); }
static Mob pig(float x, float y, float z, const char* type = "minecraft:pig") {
    Mob m; m.id = 1; m.type = type; m.x = x; m.y = y; m.z = z; return m;
}
// Walk towards +x (yaw -90) without random decisions.
static void march(Mob& m) { m.yaw = m.targetYaw = -90; m.walkTicks = 100000; m.thinkTicks = 100000; }
static void run(Mob& m, int ticks, bool wander = false) {
    const mobs::MobWorld w = mobs::realWorld();
    for (int i = 0; i < ticks; i++) mobs::step(m, w, rng, wander);
}

int main() {
    // Flat terrain: the floor surface is y = 4.
    Mob m = pig(0.5f, 12, 0.5f);
    run(m, 100);
    CHECK(fabs(m.y - 4) < 0.01f && m.onGround);

    put(3, 4, 10, "minecraft:stone");                       // one block: jumps up and over
    m = pig(0.5f, 4, 10.5f); march(m);
    float highest = 0;
    for (int i = 0; i < 120; i++) { run(m, 1, true); highest = max(highest, m.y); }
    CHECK(highest >= 5.0f && m.x > 4.5f);

    put(3, 4, 20, "minecraft:stone"); put(3, 5, 20, "minecraft:stone");     // two blocks: a wall
    m = pig(0.5f, 4, 20.5f); march(m);
    for (int i = 0; i < 120; i++) { run(m, 1, true); CHECK(mobs::fits(mobs::realWorld(), m.type, m.x, m.y, m.z)); }
    CHECK(m.x <= 2.56f && m.y < 5.5f);

    put(3, 4, 30, "minecraft:oak_fence");                    // fences are 1.5 high: not climbable
    m = pig(0.5f, 4, 30.5f); march(m);
    run(m, 120, true);
    CHECK(m.x < 3.0f);

    recordBlockEdit(3, 4, 40, "minecraft:smooth_stone_slab",
                    computeBlockHash("minecraft:smooth_stone_slab", {{"minecraft:vertical_half", BlockStateValue::ofString("bottom")}}));
    m = pig(0.5f, 4, 40.5f); march(m);
    highest = 0;
    for (int i = 0; i < 60; i++) { run(m, 1, true); highest = max(highest, m.y); }
    CHECK(fabs(highest - 4.5f) < 0.01f);                     // walked up, no jump

    // A platform 6 above the floor: a walking mob stops at the edge; without floor it falls.
    for (int x = 0; x <= 4; x++) put(x, 9, 50, "minecraft:stone");
    m = pig(0.5f, 10, 50.5f); march(m);
    run(m, 200, true);
    CHECK(fabs(m.y - 10) < 0.01f && m.x < 5.5f);
    for (int x = 0; x <= 6; x++) put(x, 9, 50, "minecraft:air");
    run(m, 60);
    CHECK(fabs(m.y - 4) < 0.01f);

    // A walled pool of water, 3 deep: floats near the surface, then walks out.
    for (int x = 9; x <= 15; x++)
        for (int y = 4; y <= 6; y++)
            for (int z = 59; z <= 61; z++) {
                const bool wall = x == 9 || x == 15 || z == 59 || z == 61;
                if (wall) put(x, y, z, "minecraft:stone");
                else recordBlockEdit(x, y, z, "minecraft:water",
                                     computeBlockHash("minecraft:water", {{"liquid_depth", BlockStateValue::ofInt(0)}}));
            }
    m = pig(11.5f, 4, 60.5f);
    run(m, 200);
    CHECK(m.y > 5.8f && m.y < 6.9f);
    march(m);
    run(m, 200, true);
    CHECK(m.x > 15.0f);

    // Lava: sinks to the bottom.
    for (int y = 4; y <= 6; y++)
        recordBlockEdit(20, y, 70, "minecraft:lava", computeBlockHash("minecraft:lava", {{"liquid_depth", BlockStateValue::ofInt(0)}}));
    m = pig(20.5f, 6.5f, 70.5f);
    run(m, 300);
    CHECK(fabs(m.y - 4) < 0.05f);

    put(0, 4, 80, "minecraft:stone");                        // a block placed into a mob pushes it out
    m = pig(0.5f, 4, 80.5f);
    run(m, 2);
    CHECK(mobs::fits(mobs::realWorld(), m.type, m.x, m.y, m.z));

    // 600 ticks of free wandering among all of the above never ends inside a block.
    vector<Mob> herd;
    const char* types[] = {"minecraft:pig", "minecraft:cow", "minecraft:sheep", "minecraft:chicken"};
    for (int i = 0; i < 50; i++) herd.push_back(pig(float(i % 10) * 2 - 6.5f, 8, float(i / 10) * 4 + 0.5f, types[i % 4]));
    const mobs::MobWorld w = mobs::realWorld();
    bool turned = false, moved = false;
    int inside = 0;
    const auto start = chrono::steady_clock::now();
    for (int t = 0; t < 600; t++)
        for (Mob& h : herd) {
            const float x = h.x;
            CHECK(mobs::step(h, w, rng, true));
            turned = turned || h.headYaw != h.yaw;
            moved = moved || h.x != x;
            if (!mobs::fits(w, h.type, h.x, h.y, h.z)) inside++;
        }
    const double ms = chrono::duration<double, milli>(chrono::steady_clock::now() - start).count() / 600;
    CHECK(inside == 0 && turned && moved);
    printf("50 mobs: %.2f ms per tick\n", ms);

    // Round robin: with a limit of 2, three mobs all get a turn.
    for (int i = 0; i < 3; i++) mobs::spawn("pig", 0, float(i), 4, 0, 0, 10);
    set<int64_t> served;
    for (int t = 0; t < 2; t++) {
        const auto batch = mobs::nextBatch(2, [](const Mob&) { return true; });
        CHECK(batch.size() == 2);
        served.insert(batch.begin(), batch.end());
    }
    CHECK(served.size() == 3);
    CHECK(mobs::nextBatch(5, [](const Mob&) { return false; }).empty());

    Mob sent = pig(1, 2, 3); sent.yaw = 90; sent.headYaw = -90; sent.onGround = true;
    const vector<uint8_t> pk = mobs::movePacket(sent);
    CHECK(pk.size() == 18 && pk[0] == 18 && pk[2] == 1 && pk[16] == 64 && pk[17] == 192);

    // ---- health, panic, death, falling damage, sounds ----
    CHECK(mobs::maxHealthOf("minecraft:pig") == 10 && mobs::maxHealthOf("minecraft:chicken") == 4);
    m = pig(40.5f, 4, 100.5f);
    run(m, 2);
    CHECK(mobs::attack(m, 1, 39, 100.5f, 0.3f) && m.health == 9 && m.panicTicks > 0 && (m.events & mobs::kHurt));
    CHECK(!mobs::attack(m, 1, 39, 100.5f, 0.3f));                       // half a second of invulnerability
    run(m, 20);
    CHECK(m.x > 41.5f);                                                 // knocked and running away
    run(m, 100);
    CHECK(m.panicTicks == 0);
    float x0 = m.x, z0 = m.z;
    run(m, 100);
    CHECK(m.x == x0 && m.z == z0);                                      // calm again: stands (wander off)
    m.events = 0; m.hurtTicks = 0;
    CHECK(mobs::damage(m, 100) && m.health == 0 && (m.events & mobs::kDeath) && !mobs::damage(m, 1));
    int lived = 0;
    while (lived < 50 && mobs::step(m, mobs::realWorld(), rng, true)) lived++;
    CHECK(lived == 19);

    m = pig(44.5f, 14, 100.5f);                                         // a 10 block fall
    run(m, 100);
    CHECK(m.health == 3);
    m = pig(46.5f, 14, 100.5f, "minecraft:chicken");
    m.health = 4;
    run(m, 200);
    CHECK(m.health == 4 && fabs(m.y - 4) < 0.01f);

    // Panic never leads off a cliff or into lava: a 7x7 platform, and a floor ringed by lava.
    for (int x = 60; x <= 66; x++) for (int z = 0; z <= 6; z++) put(x, 11, z, "minecraft:stone");
    for (int x = 80; x <= 86; x++) for (int z = 0; z <= 6; z++) {
        const bool edge = x == 80 || x == 86 || z == 0 || z == 6;
        if (edge) recordBlockEdit(x, 4, z, "minecraft:lava", computeBlockHash("minecraft:lava", {{"liquid_depth", BlockStateValue::ofInt(0)}}));
    }
    for (float cx : {63.5f, 83.5f}) {
        m = pig(cx, cx < 70 ? 12.0f : 4.0f, 3.5f);
        run(m, 2);
        const float y0 = m.y;
        for (int i = 0; i < 1000; i++) {
            if (m.panicTicks < 2) { m.panicTicks = 100; m.thinkTicks = 1; }
            run(m, 1);
            CHECK(fabs(m.y - y0) < 0.01f && m.health == 10);
        }
    }

    m = pig(90.5f, 4, 100.5f);                                          // ambient and step sounds are raised
    run(m, 1000, true);
    CHECK((m.events & mobs::kAmbient) && (m.events & mobs::kStep));
    CHECK(mobs::soundFor("minecraft:pig", mobs::kHurt) == "mob.pig.say" && mobs::soundFor("minecraft:pig", mobs::kDeath) == "mob.pig.death");
    CHECK(mobs::soundFor("minecraft:cow", mobs::kDeath) == "mob.cow.hurt" && mobs::soundFor("minecraft:sheep", mobs::kStep) == "mob.sheep.step");
    CHECK((mobs::eventPacket(1, 2) == vector<uint8_t>{27, 1, 2, 0, 0}));

    if (failures) { printf("%d mob physics test(s) FAILED\n", failures); return 1; }
    printf("mob physics tests passed\n");
    return 0;
}
