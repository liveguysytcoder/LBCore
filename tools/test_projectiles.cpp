// Projectiles: the numbers, flight, landing, hits on players, pickup, tridents, thrown items, the player's use / release
// actions, saving, and that nothing ever changes a block. No network: packets are recorded. One tick() call = one tick.
#include "../Config/Config.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Server/ItemRules.h"
#include "../LBBNet/Server/ProjectileRules.h"
#include "../LBBNet/Server/RangedUse.h"
#include "../LBBNet/Server/Survival.h"
#include "../LBBNet/Server/Tick.h"
#include "../LBBNet/Server/ToolRules.h"
#include "../LBBNet/World/EntitySave.h"
#include "../LBBNet/World/ExperienceOrbs.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/Projectiles.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace std;
namespace fs = std::filesystem;
using projrules::Kind;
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
static bool nearEq(float a, float b, float eps = 0.01f) { return fabsf(a - b) < eps; }

constexpr int kX = 7000, kZ = 7000, kFloor = 100;
constexpr float kEye = 1.62f;

static fs::path g_dir;
static void config(bool damage, bool pvp) {
    ofstream(g_dir / "server.properties") << "damage=" << (damage ? "true" : "false") << "\npvp=" << (pvp ? "true" : "false") << "\n";
    loadConfig((g_dir / "server.properties").string());
}
static void block(int x, int y, int z, const char* name) { recordBlockEdit(x, y, z, name); }

static ClientState g_p[6];
static void reset() {
    projectiles::forgetAll();
    g_clients.clear();
    g_sent.clear();
    config(true, true);
}
static ClientState& player(int i, float x, float feet, float z, int32_t mode = gm::Survival) {
    ClientState& p = g_p[i];
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.entityId = 2 + i; p.displayName = "P" + to_string(i);
    p.gameMode = mode;
    p.posX = x; p.posY = feet + kEye; p.posZ = z;
    p.sentChunks.insert({int(floorf(x / 16)), int(floorf(z / 16))});
    g_clients.push_back(&p);
    return p;
}
static void give(Slot& s, const char* name, int count = 1, uint32_t aux = 0) {
    s = Slot();
    s.name = string("minecraft:") + name; s.count = uint16_t(count); s.aux = aux; s.stackNetworkId = 1;
    if (!itemIdForName(s.name)) { printf("unknown item %s\n", name); failures++; }
}
static void enchant(Slot& s, int id, int lvl) {
    auto list = itemrules::enchants(s.nbt);
    list.push_back({id, lvl});
    itemrules::setEnchants(s.nbt, list);
}
static void run(int n) { for (int i = 0; i < n; i++) projectiles::tick(); }
static void clockTicks(int n) { for (int i = 0; i < n; i++) ticking::advanceTime(); }

// ---- reading the module through its own save format
static float real(const Tag& t, const char* k) { const int32_t b = int32_t(t.get(k)->i); float f; memcpy(&f, &b, 4); return f; }
static int64_t integer(const Tag& t, const char* k) { return t.get(k)->i; }
static Tag one(size_t i = 0) { return projectiles::save().list.at(i); }

static projectiles::Launch arrow(float x, float y, float z, float vx, float vy, float vz) {
    projectiles::Launch l;
    l.x = x; l.y = y; l.z = z; l.vx = vx; l.vy = vy; l.vz = vz;
    l.item.name = "minecraft:arrow"; l.item.count = 1;
    return l;
}
static projectiles::Launch trident(float x, float y, float z, float vx, float vy, float vz) {
    projectiles::Launch l = arrow(x, y, z, vx, vy, vz);
    l.kind = Kind::Trident;
    l.baseDamage = 8.0f;
    give(l.item, "trident");
    enchant(l.item, toolrules::kUnbreaking, 3);
    itemrules::setDamage(l.item, 7);
    return l;
}

// ---------------------------------------------------------------- A. numbers
static void testRules() {
    using namespace projrules;
    CHECK(arrowBaseDamage(0) == 2.0f && arrowBaseDamage(5) == 5.0f);
    CHECK(arrowHitDamage(3.0f, 2.0f, false, 0) == 6 && arrowHitDamage(3.0f, arrowBaseDamage(5), false, 0) == 15);
    CHECK(arrowHitDamage(3.15f, 2.0f, false, 0) == 7 && arrowHitDamage(3.0f, 2.0f, true, 4) == 10);
    CHECK(arrowHitDamage(0.0f, 2.0f, false, 0) == 1);
    CHECK(bowPower(0) == 0 && bowPower(1) == 0 && bowPower(2) == 0);
    CHECK(nearEq(bowPower(3), 0.1075f, 1e-3f) && nearEq(bowPower(5), 0.1875f, 1e-4f) && nearEq(bowPower(10), 0.41667f, 1e-4f));
    CHECK(nearEq(bowPower(15), 0.6875f, 1e-4f) && bowPower(20) == 1.0f && bowPower(60) == 1.0f);
    CHECK(bowSpeed(1.0f) == 3.0f && bowCrit(1.0f) && !bowCrit(0.99f));
    CHECK(crossbowChargeTicks(0) == 25 && crossbowChargeTicks(1) == 20 && crossbowChargeTicks(2) == 15 && crossbowChargeTicks(3) == 10);
    CHECK(crossbowChargeTicks(9) == 0 && crossbowSpeed() == 3.15f && tridentMinDrawTicks() == 10 && tridentSpeed() == 2.5f);
    auto same = [](Flight f, float g, float d, float w, float h) { return f.gravity == g && f.drag == d && f.dragWater == w && f.halfSize == h; };
    CHECK(same(flightOf(Kind::Arrow), 0.05f, 0.99f, 0.60f, 0.25f) && same(flightOf(Kind::Trident), 0.05f, 0.99f, 0.99f, 0.25f));
    for (Kind k : {Kind::Snowball, Kind::Egg, Kind::EnderPearl}) CHECK(same(flightOf(k), 0.03f, 0.99f, 0.80f, 0.125f));
    CHECK(same(flightOf(Kind::XpBottle), 0.07f, 0.99f, 0.80f, 0.125f));
    CHECK(throwableFor("minecraft:snowball")->speed == 1.5f && throwableFor("minecraft:egg")->cooldownTicks == 4);
    CHECK(throwableFor("minecraft:ender_pearl")->cooldownTicks == 20 && throwableFor("minecraft:experience_bottle")->pitchOffsetDeg == -20.0f);
    CHECK(throwableFor("minecraft:stick") == nullptr);
    CHECK(nearEq(punchStrength(2), 1.6f, 1e-5f) && punchStrength(0) == 0.4f && flameTicks() == 100 && arrowDespawnTicks() == 1200);
}

// ---------------------------------------------------------------- B. flight
static void compareFlight(projectiles::Launch l, float gravity, float drag, int ticks) {
    float x = l.x, y = l.y, z = l.z, vx = l.vx, vy = l.vy, vz = l.vz;
    projectiles::launch(l);
    for (int i = 0; i < ticks; i++) {
        projectiles::tick();
        x += vx; y += vy; z += vz; vx *= drag; vy *= drag; vz *= drag; vy -= gravity;
        const Tag t = one();
        CHECK(nearEq(real(t, "x"), x, 1e-3f) && nearEq(real(t, "y"), y, 1e-3f) && nearEq(real(t, "z"), z, 1e-3f));
    }
}
static void testFlight() {
    reset();
    compareFlight(arrow(kX + 0.5f, 200, kZ + 0.5f, 0, 0, 3.0f), 0.05f, 0.99f, 30);
    reset();
    compareFlight(trident(kX + 0.5f, 200, kZ + 0.5f, 0, 0, 2.5f), 0.05f, 0.99f, 30);
    reset();
    for (int x = kX - 1; x <= kX + 1; x++) for (int z = kZ + 98; z <= kZ + 112; z++) for (int y = 145; y <= 152; y++) block(x, y, z, "minecraft:water");
    compareFlight(arrow(kX + 0.5f, 150.5f, kZ + 100.5f, 0, 0, 1.0f), 0.05f, 0.60f, 4);
    reset();
    projectiles::launch(arrow(kX + 0.5f, 200, kZ + 0.5f, 0, 1.0f, 0.2f));
    float top = 200;
    for (int i = 0; i < 40; i++) { run(1); top = max(top, real(one(), "y")); }
    CHECK(top > 208 && real(one(), "y") < top - 3 && real(one(), "vy") < 0);
}

// ---------------------------------------------------------------- C. landing
static void testLanding() {
    reset();
    for (int x = kX - 2; x <= kX + 2; x++) for (int y = 115; y <= 125; y++) block(x, y, kZ + 10, "minecraft:stone");
    for (float start : {0.5f, 0.63f, 0.91f}) {                 // different phases of the 0.2 sub-steps
        projectiles::forgetAll();
        projectiles::launch(arrow(kX + 0.5f, 121, kZ + start, 0, 0, 3.0f));
        run(6);
        CHECK(integer(one(), "Stuck") == 1 && fabsf(real(one(), "z") - (kZ + 10)) < 0.1f);
        run(20);
        CHECK(integer(one(), "Stuck") == 1);                   // the support check keeps it there
    }
    // the block goes away: falling within 6 ticks
    const float y0 = real(one(), "y");
    for (int x = kX - 2; x <= kX + 2; x++) for (int y = 115; y <= 125; y++) block(x, y, kZ + 10, "minecraft:air");
    run(6);
    CHECK(integer(one(), "Stuck") == 0);
    run(3);
    CHECK(real(one(), "y") < y0);
    // a floor, and the despawn
    reset();
    for (int x = kX - 2; x <= kX + 2; x++) for (int z = kZ - 2; z <= kZ + 2; z++) block(x, kFloor, z, "minecraft:stone");
    projectiles::launch(arrow(kX + 0.5f, kFloor + 6, kZ + 0.5f, 0, -1.0f, 0));
    int t = 0;
    while (t < 20 && integer(one(), "Stuck") == 0) { run(1); t++; }
    CHECK(integer(one(), "Stuck") == 1 && fabsf(real(one(), "y") - (kFloor + 1)) < 0.1f && integer(one(), "StuckTicks") == 0);
    run(1199);
    CHECK(projectiles::count() == 1);
    run(1);
    CHECK(projectiles::count() == 0);
    // nothing changed a block
    for (int x = kX - 2; x <= kX + 2; x++) for (int z = kZ - 2; z <= kZ + 2; z++) {
        CHECK(trueBlockAt(x, kFloor, z) == "minecraft:stone");
        CHECK(trueBlockAt(x, kFloor + 1, z) == "minecraft:air");
    }
    // lobby: tridents, pearls and bottles thrown into a block leave it as it is
    reset();
    ClientState& p = player(0, kX + 0.5f, kFloor + 1, kZ - 1.5f);
    for (Kind k : {Kind::Trident, Kind::EnderPearl, Kind::XpBottle}) {
        projectiles::Launch l = k == Kind::Trident ? trident(kX + 0.5f, kFloor + 3, kZ + 1.5f, 0, -1.5f, 0) : arrow(kX + 0.5f, kFloor + 3, kZ + 1.5f, 0, -1.5f, 0);
        l.kind = k; l.ownerEntityId = p.entityId;
        projectiles::launch(l);
    }
    run(10);
    for (int x = kX - 2; x <= kX + 2; x++) for (int z = kZ - 2; z <= kZ + 2; z++) {
        CHECK(trueBlockAt(x, kFloor, z) == "minecraft:stone");
        CHECK(trueBlockAt(x, kFloor + 1, z) == "minecraft:air");
    }
}

// ---------------------------------------------------------------- D. players
static const float kAir = 180;          // players up here stand on nothing: nothing else is in the way
static float motionStrength(const ClientState& to) {     // horizontal part of the last SetActorMotion, or -1
    float out = -1;
    for (auto& m : g_sent)
        if (m.first == &to && !m.second.empty() && m.second[0] == 40) {
            float x, z;
            memcpy(&x, &m.second[2], 4); memcpy(&z, &m.second[10], 4);
            out = hypotf(x, z);
        }
    return out;
}
static void shootAt(float fromZ, const ClientState* owner, int pierce = 0, int punch = 0, int flame = 0) {
    projectiles::Launch l = arrow(kX + 0.5f, kAir + 1.0f, fromZ, 0, 0, 3.0f);
    if (owner) l.ownerEntityId = owner->entityId;
    l.pierce = pierce; l.punch = punch; l.flame = flame;
    projectiles::launch(l);
}
static void testPlayers() {
    reset();
    ClientState& a = player(0, kX + 0.5f, kAir, kZ + 2.5f);
    shootAt(kZ, nullptr);
    run(1);
    CHECK(nearEq(a.vit.health, 14.0f) && projectiles::count() == 0 && nearEq(motionStrength(a), 0.4f, 1e-4f));
    {
        reset();
        ClientState& d = player(0, kX + 0.5f, kAir, kZ + 2.5f);
        const char* armor[] = {"diamond_helmet", "diamond_chestplate", "diamond_leggings", "diamond_boots"};
        for (int i = 0; i < 4; i++) give(d.armorItems[size_t(i)], armor[i]);
        shootAt(kZ, nullptr);
        run(1);
        CHECK(d.vit.health > 17.0f && d.vit.health < 20.0f);
    }
    {
        reset();
        ClientState& c = player(0, kX + 0.5f, kAir, kZ + 2.5f, gm::Creative);
        shootAt(kZ, nullptr);
        run(1);
        CHECK(c.vit.health == 20.0f && projectiles::count() == 0 && motionStrength(c) < 0);
    }
    for (int what = 0; what < 2; what++) {                        // spectators and the dead are not there
        reset();
        ClientState& s = player(0, kX + 0.5f, kAir, kZ + 2.5f, what == 0 ? gm::Spectator : gm::Survival);
        s.vit.dead = what == 1;
        shootAt(kZ, nullptr);
        run(1);
        CHECK(projectiles::count() == 1 && real(one(), "z") > kZ + 2.9f);
    }
    {                                                             // the shooter, during the first five ticks
        reset();
        ClientState& o = player(0, kX + 0.5f, kAir, kZ + 0.5f);
        projectiles::Launch l = arrow(kX + 0.5f, kAir + 1.0f, kZ + 0.5f, 0, 0, 0.01f);
        l.ownerEntityId = o.entityId;
        projectiles::launch(l);
        run(5);
        CHECK(o.vit.health == 20.0f && projectiles::count() == 1);
        run(1);
        CHECK(o.vit.health < 20.0f && projectiles::count() == 0);
    }
    {
        reset();
        ClientState& o = player(0, kX + 40.5f, kAir, kZ);
        ClientState& v = player(1, kX + 0.5f, kAir, kZ + 2.5f);
        config(true, false);
        shootAt(kZ, &o);
        run(1);
        CHECK(v.vit.health == 20.0f && projectiles::count() == 1);
        reset();
        ClientState& v2 = player(1, kX + 0.5f, kAir, kZ + 2.5f);
        config(false, true);
        shootAt(kZ, nullptr, 0, 2, 1);
        run(1);
        CHECK(v2.vit.health == 20.0f && motionStrength(v2) < 0 && v2.vit.fireTicks == 0);
        config(true, true);
    }
    {
        reset();
        ClientState& v = player(0, kX + 0.5f, kAir, kZ + 2.5f);
        shootAt(kZ, nullptr, 0, 2, 1);
        run(1);
        CHECK(nearEq(motionStrength(v), 1.6f, 1e-4f) && v.vit.fireTicks >= 100);
    }
    {                                                             // piercing II: three targets, also inside one tick
        reset();
        ClientState* t[4];
        for (int i = 0; i < 4; i++) t[i] = &player(i, kX + 0.5f, kAir, kZ + 1.0f + 0.9f * float(i));
        shootAt(kZ - 0.5f, nullptr, 2);
        run(3);
        for (int i = 0; i < 3; i++) CHECK(t[i]->vit.health < 20.0f);
        CHECK(t[3]->vit.health == 20.0f && projectiles::count() == 0);
    }
}

static bool sentText(const char* key) {
    const string k = key;
    for (auto& m : g_sent)
        if (!m.second.empty() && m.second[0] == 9 && search(m.second.begin(), m.second.end(), k.begin(), k.end()) != m.second.end()) return true;
    return false;
}
static void testDeathMessages() {
    for (int shot = 0; shot < 3; shot++) {
        reset();
        ClientState& v = player(1, kX + 0.5f, kAir, kZ + 2.0f);
        ClientState& a = player(0, kX + 40.5f, kAir, kZ);
        v.vit.health = 1;
        projectiles::Launch l = shot == 1 ? trident(kX + 0.5f, kAir + 1, kZ, 0, 0, 2.5f) : arrow(kX + 0.5f, kAir + 1, kZ, 0, 0, 3.0f);
        if (shot < 2) l.ownerEntityId = a.entityId;
        projectiles::launch(l);
        run(1);
        CHECK(v.vit.dead);
        CHECK(sentText(shot == 0 ? "death.attack.arrow" : shot == 1 ? "death.attack.trident" : "death.attack.generic"));
    }
}

// ---------------------------------------------------------------- E. pickup
static int countOf(const ClientState& p, const char* name, uint32_t aux = 0) {
    int n = 0;
    for (const Slot& s : p.mainInventory) if (s.count && s.name == string("minecraft:") + name && s.aux == aux) n += s.count;
    return n;
}
static void floorPlate() {
    for (int x = kX - 3; x <= kX + 3; x++) for (int z = kZ - 3; z <= kZ + 8; z++) {
        block(x, kFloor, z, "minecraft:stone");
        for (int y = kFloor + 1; y <= kFloor + 5; y++) block(x, y, z, "minecraft:air");
    }
}
static void stick(projectiles::Launch l) {
    l.x = kX + 0.5f; l.y = kFloor + 3; l.z = kZ + 0.5f; l.vx = 0; l.vy = -1.2f; l.vz = 0;
    projectiles::launch(l);
    for (int i = 0; i < 10 && integer(one(projectiles::count() - 1), "Stuck") == 0; i++) run(1);
}
static void testPickup() {
    floorPlate();
    reset();
    projectiles::Launch l = arrow(0, 0, 0, 0, 0, 0);
    l.item.aux = 6;                                                // a tipped arrow stays what it is
    stick(l);
    ClientState& p = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    run(7);
    CHECK(projectiles::count() == 1 && countOf(p, "arrow", 6) == 0);
    run(2);
    CHECK(projectiles::count() == 0 && countOf(p, "arrow", 6) == 1);

    reset();                                                       // Infinity: not pickable
    projectiles::Launch inf = arrow(0, 0, 0, 0, 0, 0);
    inf.pickup = 0;
    stick(inf);
    ClientState& p2 = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    run(20);
    CHECK(projectiles::count() == 1 && countOf(p2, "arrow") == 0);

    reset();                                                       // shot in creative
    projectiles::Launch c = arrow(0, 0, 0, 0, 0, 0);
    c.ownerCreative = true;
    stick(c);
    CHECK(integer(one(), "Pickup") == 2);
    ClientState& s = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    run(20);
    CHECK(projectiles::count() == 1 && countOf(s, "arrow") == 0);
    ClientState& cr = player(1, kX + 0.5f, kFloor + 1, kZ + 0.5f, gm::Creative);
    run(3);
    CHECK(projectiles::count() == 0 && countOf(cr, "arrow") == 0);

    reset();                                                       // full inventory
    stick(arrow(0, 0, 0, 0, 0, 0));
    ClientState& full = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    for (Slot& slot : full.mainInventory) give(slot, "stick", 64);
    run(20);
    CHECK(projectiles::count() == 1 && countOf(full, "arrow") == 0);
}

// ---------------------------------------------------------------- F. tridents
static void testTrident() {
    floorPlate();
    reset();
    ClientState& p = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f);
    give(p.mainInventory[0], "trident");
    enchant(p.mainInventory[0], toolrules::kUnbreaking, 2);
    itemrules::setDamage(p.mainInventory[0], 10);
    CHECK(!rangedUse::onUse(p));
    clockTicks(9);
    rangedUse::onRelease(p);
    CHECK(projectiles::count() == 0 && p.mainInventory[0].count == 1);       // too short
    rangedUse::onUse(p);
    clockTicks(10);
    rangedUse::onRelease(p);
    CHECK(projectiles::count() == 1 && p.mainInventory[0].count == 0);
    Slot thrown; thrown.nbt = one().get("ItemNbt")->s;
    CHECK(itemrules::damageOf(thrown) == 11 && itemrules::enchants(thrown.nbt).size() == 1 && itemrules::enchants(thrown.nbt)[0].lvl == 2);
    CHECK(real(one(), "Base") == 8.0f);

    reset();                                                       // the last point of durability
    ClientState& w = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f);
    give(w.mainInventory[0], "trident");
    itemrules::setDamage(w.mainInventory[0], 249);
    rangedUse::onUse(w);
    clockTicks(12);
    rangedUse::onRelease(w);
    CHECK(projectiles::count() == 0 && w.mainInventory[0].count == 0);

    reset();                                                       // 8 damage whatever the speed, then the bounce
    ClientState& v = player(1, kX + 0.5f, kAir, kZ + 2.0f);
    projectiles::launch(trident(kX + 0.5f, kAir + 1, kZ, 0, 0, 2.5f));
    run(1);
    CHECK(nearEq(v.vit.health, 12.0f) && projectiles::count() == 1);
    CHECK(nearEq(real(one(), "vz"), -0.025f, 1e-4f) && nearEq(real(one(), "vx"), 0.0f, 1e-4f) && nearEq(real(one(), "vy"), 0.0f, 1e-4f));
    v.vit.hurtTicks = 0;
    run(5);
    CHECK(nearEq(v.vit.health, 12.0f));                            // it does not hit twice

    reset();                                                       // without Loyalty it stays; pickup returns the same stack
    projectiles::Launch l = trident(0, 0, 0, 0, 0, 0);
    const string nbt = l.item.nbt;
    stick(l);
    run(100);
    CHECK(projectiles::count() == 1);
    ClientState& q = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    run(3);
    CHECK(projectiles::count() == 0 && q.mainInventory[0].name == "minecraft:trident" && q.mainInventory[0].nbt == nbt && q.mainInventory[0].count == 1);

    for (int x = kX - 3; x <= kX + 3; x++) for (int y = kFloor + 1; y <= kFloor + 5; y++) block(x, y, kZ + 7, "minecraft:stone");
    for (int level = 1; level <= 3; level++) {                     // Loyalty
        reset();
        ClientState& o = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f);
        projectiles::Launch r = trident(kX + 0.5f, kFloor + 2.5f, kZ - 1.5f, 0, 0.1f, 2.5f);
        r.loyalty = level; r.ownerEntityId = o.entityId;
        projectiles::launch(r);
        run(60);
        CHECK(projectiles::count() == 0 && countOf(o, "trident") == 1);
    }
    {
        reset();
        ClientState& o = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f);
        projectiles::Launch r = trident(kX + 0.5f, kFloor + 2.5f, kZ - 1.5f, 0, 0.1f, 2.5f);
        r.loyalty = 3; r.ownerEntityId = o.entityId;
        projectiles::launch(r);
        run(8);                                                    // stuck in the wall, not yet returning
        const int before = int(saveDroppedItems().list.size());
        g_clients.clear();                                         // the owner leaves
        run(10);
        CHECK(projectiles::count() == 0 && int(saveDroppedItems().list.size()) == before + 1);
    }
    for (int x = kX - 3; x <= kX + 3; x++) for (int y = kFloor + 1; y <= kFloor + 5; y++) block(x, y, kZ + 7, "minecraft:air");
    {                                                              // melee is what it was
        reset();
        ClientState& attacker = player(0, kX + 0.5f, kAir, kZ);
        ClientState& victim = player(1, kX + 0.5f, kAir, kZ + 1.5f);
        give(attacker.mainInventory[0], "trident");
        CHECK(survival::handleAttack(attacker, uint64_t(victim.entityId)));
        CHECK(nearEq(victim.vit.health, 11.0f) && itemrules::damageOf(attacker.mainInventory[0]) == 1);
    }
}

// ---------------------------------------------------------------- G. thrown items
static void testThrown() {
    floorPlate();
    reset();
    {
        ClientState& v = player(1, kX + 0.5f, kAir, kZ + 1.5f);
        projectiles::Launch l = arrow(kX + 0.5f, kAir + 1, kZ, 0, 0, 1.5f);
        l.kind = Kind::Snowball;
        projectiles::launch(l);
        run(2);
        CHECK(v.vit.health == 20.0f && nearEq(motionStrength(v), 0.4f, 1e-4f) && projectiles::count() == 0);
        for (int x = kX - 1; x <= kX + 1; x++) for (int y = kAir; y <= kAir + 2; y++) block(x, int(y), kZ + 30, "minecraft:stone");
        projectiles::Launch w = arrow(kX + 0.5f, kAir + 1, kZ + 27.5f, 0, 0, 1.5f);
        w.kind = Kind::Snowball;
        projectiles::launch(w);
        run(4);
        CHECK(projectiles::count() == 0);
    }
    reset();
    ClientState& p = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    p.pitch = -80;                                                 // up and away, so nothing lands during the test
    give(p.mainInventory[0], "snowball", 5);
    CHECK(rangedUse::onUse(p) && p.mainInventory[0].count == 4 && projectiles::count() == 1);
    CHECK(rangedUse::onUse(p) && p.mainInventory[0].count == 4 && projectiles::count() == 1);    // cooling down
    clockTicks(3);
    rangedUse::onUse(p);
    CHECK(projectiles::count() == 1);
    clockTicks(1);
    rangedUse::onUse(p);
    CHECK(projectiles::count() == 2 && p.mainInventory[0].count == 3);
    p.gameMode = gm::Creative;
    clockTicks(4);
    rangedUse::onUse(p);
    CHECK(projectiles::count() == 3 && p.mainInventory[0].count == 3);
    p.gameMode = gm::Spectator;
    clockTicks(4);
    CHECK(rangedUse::onUse(p) && projectiles::count() == 3);

    // experience bottle: 20 degrees upward, orbs where it breaks
    reset();
    ClientState& x = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
    give(x.mainInventory[0], "experience_bottle", 2);
    clockTicks(10);
    rangedUse::onUse(x);
    CHECK(nearEq(real(one(), "vy"), 0.7f * sinf(20.0f * 3.14159265f / 180.0f), 0.03f));
    const size_t orbsBefore = orbs::count();
    run(60);
    CHECK(projectiles::count() == 0 && orbs::count() > orbsBefore);

    // ender pearl
    for (int mode : {int(gm::Survival), int(gm::Creative)}) {
        reset();
        ClientState& e = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f, mode);
        give(e.mainInventory[0], "ender_pearl", 3);
        e.pitch = 20;                                              // at the floor, a few blocks ahead
        clockTicks(30);
        rangedUse::onUse(e);
        CHECK(projectiles::count() == 1);
        clockTicks(19);
        rangedUse::onUse(e);
        CHECK(projectiles::count() == 1);                          // 20 ticks of cooldown
        run(20);
        CHECK(projectiles::count() == 0 && e.posZ > kZ - 0.5f && nearEq(e.posY, kFloor + 1 + kEye, 0.05f));
        CHECK(nearEq(e.vit.health, mode == gm::Survival ? 15.0f : 20.0f));
        CHECK(e.vit.graceTicks == 0);                              // a pearl grants no protection
        clockTicks(1);
        rangedUse::onUse(e);
        CHECK(projectiles::count() == 1);
    }
    {                                                              // inside blocks and no room to raise: stays put
        reset();
        ClientState& e = player(0, kX + 0.5f, kFloor + 1, kZ - 2.5f);
        for (int y = kFloor + 1; y <= kFloor + 5; y++) block(kX + 2, y, kZ + 5, "minecraft:stone");
        projectiles::Launch l = arrow(kX + 2.5f, kFloor + 1.5f, kZ + 5.5f, 0, 0, 0.1f);
        l.kind = Kind::EnderPearl; l.ownerEntityId = e.entityId;
        projectiles::launch(l);
        run(1);
        CHECK(projectiles::count() == 0 && nearEq(e.posZ, kZ - 2.5f) && e.vit.health == 20.0f);
        for (int y = kFloor + 1; y <= kFloor + 5; y++) block(kX + 2, y, kZ + 5, "minecraft:air");
    }
}

// ---------------------------------------------------------------- H. use and release
static float yawDegrees(const Tag& t) { return atan2f(-real(t, "vx"), real(t, "vz")) * 180.0f / 3.14159265f; }
static ClientState& archer(const char* weapon, int32_t mode = gm::Survival) {
    reset();
    ClientState& p = player(0, kX + 0.5f, 220, kZ + 0.5f, mode);
    give(p.mainInventory[0], weapon);
    give(p.mainInventory[5], "arrow", 10);
    return p;
}
static void draw(ClientState& p, int ticks) {
    rangedUse::onUse(p);
    clockTicks(ticks);
    rangedUse::onRelease(p);
}
static bool loaded(const Slot& s) { string n; int a; return itemrules::chargedItem(s.nbt, n, a); }
// Sets LB_RANGED_NO_START, or removes it when value is null. MSVC has no setenv / unsetenv.
static void setNoStart(const char* value) {
#ifdef _WIN32
    _putenv_s("LB_RANGED_NO_START", value ? value : "");      // an empty value removes it
#else
    if (value) setenv("LB_RANGED_NO_START", value, 1);
    else unsetenv("LB_RANGED_NO_START");
#endif
}

static void testUse() {
    {
        ClientState& p = archer("bow");
        draw(p, 20);
        CHECK(projectiles::count() == 1 && p.mainInventory[5].count == 9 && itemrules::damageOf(p.mainInventory[0]) == 1);
        CHECK(integer(one(), "Pickup") == 1 && integer(one(), "Crit") == 1 && nearEq(real(one(), "vz"), 3.0f, 0.15f));
    }
    {
        ClientState& p = archer("bow");
        draw(p, 1);
        CHECK(projectiles::count() == 0 && p.mainInventory[5].count == 10 && itemrules::damageOf(p.mainInventory[0]) == 0);
        setNoStart(nullptr);
        rangedUse::onRelease(p);                                   // no start
        CHECK(projectiles::count() == 0 && p.mainInventory[5].count == 10);
        setNoStart("1");
        rangedUse::onRelease(p);
        CHECK(projectiles::count() == 1 && p.mainInventory[5].count == 9);
        setNoStart(nullptr);
    }
    {
        ClientState& p = archer("bow");
        p.mainInventory[5] = Slot();
        draw(p, 20);
        CHECK(projectiles::count() == 0);
    }
    {
        ClientState& p = archer("bow");
        enchant(p.mainInventory[0], toolrules::kInfinity, 1);
        enchant(p.mainInventory[0], toolrules::kPower, 5);
        enchant(p.mainInventory[0], toolrules::kPunch, 2);
        enchant(p.mainInventory[0], toolrules::kFlame, 1);
        draw(p, 20);
        CHECK(projectiles::count() == 1 && p.mainInventory[5].count == 10 && integer(one(), "Pickup") == 0);
        CHECK(real(one(), "Base") == 5.0f && integer(one(), "Punch") == 2 && integer(one(), "Flame") == 1);
    }
    {
        ClientState& p = archer("bow", gm::Creative);
        draw(p, 20);
        CHECK(projectiles::count() == 1 && p.mainInventory[5].count == 10 && itemrules::damageOf(p.mainInventory[0]) == 0 && integer(one(), "Pickup") == 2);
    }
    {
        ClientState& p = archer("bow");
        rangedUse::onUse(p);
        clockTicks(20);
        p.selectedHotbarSlot = 5;
        rangedUse::onRelease(p);
        p.selectedHotbarSlot = 0;
        CHECK(projectiles::count() == 0 && p.mainInventory[5].count == 10);
    }
    {
        ClientState& p = archer("crossbow");
        draw(p, 24);
        CHECK(!loaded(p.mainInventory[0]) && p.mainInventory[5].count == 10);
        draw(p, 25);
        CHECK(loaded(p.mainInventory[0]) && p.mainInventory[5].count == 9 && projectiles::count() == 0);
        CHECK(itemrules::damageOf(p.mainInventory[0]) == 0);
        rangedUse::onRelease(p);                                   // the release of the loading click
        clockTicks(30);
        rangedUse::onRelease(p);
        CHECK(p.mainInventory[5].count == 9);                      // cannot be loaded twice
        CHECK(rangedUse::onUse(p));
        CHECK(!loaded(p.mainInventory[0]) && itemrules::damageOf(p.mainInventory[0]) == 1 && projectiles::count() == 1);
        CHECK(integer(one(), "Crit") == 1 && nearEq(real(one(), "vz"), 3.15f, 0.15f));
    }
    {
        ClientState& p = archer("crossbow");
        enchant(p.mainInventory[0], toolrules::kQuickCharge, 3);
        enchant(p.mainInventory[0], toolrules::kMultishot, 1);
        draw(p, 10);
        CHECK(loaded(p.mainInventory[0]) && p.mainInventory[5].count == 9);
        rangedUse::onUse(p);
        CHECK(projectiles::count() == 3 && itemrules::damageOf(p.mainInventory[0]) == 1);
        CHECK(nearEq(yawDegrees(one(0)), 0, 2) && nearEq(yawDegrees(one(1)), 10, 2) && nearEq(yawDegrees(one(2)), -10, 2));
        CHECK(integer(one(0), "Pickup") == 1 && integer(one(1), "Pickup") == 0 && integer(one(2), "Pickup") == 0);
    }
    {                                                              // through the real ItemUse path: click on a block throws
        reset();
        floorPlate();
        ClientState& p = player(0, kX + 0.5f, kFloor + 1, kZ + 0.5f);
        give(p.mainInventory[0], "egg", 3);
        ItemUseTx tx;
        tx.actionType = 0; tx.bx = kX; tx.by = kFloor; tx.bz = kZ + 2; tx.face = 1; tx.hotbarSlot = 0;
        clockTicks(10);
        handleItemUse(-1, sockaddr_in{}, p, tx);
        CHECK(projectiles::count() == 1 && p.mainInventory[0].count == 2 && trueBlockAt(kX, kFloor + 1, kZ + 2) == "minecraft:air");
    }
}

// ---------------------------------------------------------------- I. saving
static void testSaving() {
    floorPlate();
    reset();
    stick(arrow(0, 0, 0, 0, 0, 0));
    projectiles::Launch c = arrow(0, 0, 0, 0, 0, 0);
    c.ownerCreative = true;
    stick(c);
    projectiles::Launch s = arrow(kX + 0.5f, 200, kZ, 0.5f, 0.2f, 0);
    s.kind = Kind::Snowball; s.pickup = 0; give(s.item, "snowball");
    const uint64_t rev = projectiles::revision();
    projectiles::launch(s);
    CHECK(projectiles::revision() != rev);
    projectiles::Launch t = trident(kX + 0.5f, 200, kZ, 0, 0, 1.0f);
    t.loyalty = 3;
    projectiles::launch(t);
    const Tag saved = projectiles::save();
    projectiles::forgetAll();
    projectiles::load(saved);
    CHECK(projectiles::count() == 4);
    const Tag again = projectiles::save();
    for (size_t i = 0; i < 4; i++) {
        for (const char* k : {"x", "y", "z"}) CHECK(real(again.list[i], k) == real(saved.list[i], k));
        for (const char* k : {"Pickup", "Stuck", "ItemCount", "ItemAux"}) CHECK(integer(again.list[i], k) == integer(saved.list[i], k));
        CHECK(again.list[i].get("ItemNbt")->s == saved.list[i].get("ItemNbt")->s);
        CHECK(again.list[i].get("Kind")->s == saved.list[i].get("Kind")->s);
    }
    CHECK(integer(again.list[3], "Loyalty") == 0);
    run(30);
    CHECK(projectiles::count() == 4 && integer(projectiles::save().list[0], "Stuck") == 1);

    Tag bad = saved;
    const Tag good = saved.list[0];
    bad.list.assign(6, good);
    bad.list[1].fields["ItemCount"].i = -4;
    const float nan = NAN; int32_t bits; memcpy(&bits, &nan, 4);
    bad.list[2].fields["x"].i = bits;
    bad.list[3].fields["Kind"].s = "fireball";
    bad.list[4].fields["y"].type = 8;
    Tag junk; junk.type = 3;
    bad.list[5] = junk;
    projectiles::forgetAll();
    projectiles::load(bad);
    CHECK(projectiles::count() == 1);
    Tag notAList; notAList.type = 3;
    projectiles::load(notAList);
    CHECK(projectiles::count() == 1);
    projectiles::forgetAll();
    CHECK(projectiles::save().list.empty());
}

// The real entity file (EntitySave.cpp): nothing is written while there is nothing to save, and projectiles come back.
static void testNoEntityFile() {
    reset();
    fs::create_directories(g_dir / "none");
    loadEntities((g_dir / "none").string());
    saveEntities();
    CHECK(!fs::exists(g_dir / "none" / "entities.nbt"));
}
static void testEntityFile() {
    floorPlate();
    reset();
    fs::create_directories(g_dir / "some");
    loadEntities((g_dir / "some").string());
    stick(arrow(0, 0, 0, 0, 0, 0));
    const float y = real(one(), "y");
    saveEntities();
    CHECK(fs::exists(g_dir / "some" / "entities.nbt"));
    projectiles::forgetAll();
    loadEntities((g_dir / "some").string());
    CHECK(projectiles::count() == 1 && integer(one(), "Stuck") == 1 && real(one(), "y") == y && integer(one(), "Pickup") == 1);
}

int main() {
    getConfig();
    g_dir = fs::temp_directory_path() / "lbcore_projectiles_test";
    fs::remove_all(g_dir);
    fs::create_directories(g_dir);
    setNoStart(nullptr);
    testNoEntityFile();                  // first: no other module holds anything yet
    testRules();
    testFlight();
    testLanding();
    testPlayers();
    testDeathMessages();
    testPickup();
    testTrident();
    testThrown();
    testUse();
    testSaving();
    testEntityFile();
    fs::remove_all(g_dir);
    if (failures) { printf("%d projectile test(s) FAILED\n", failures); return 1; }
    printf("projectile tests passed\n");
    return 0;
}
