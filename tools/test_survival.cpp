// Survival rules: damage sources, armor, hunger and healing, death and drops, PvP, eating, the config
// switches and saving of health. No network: the packet senders are stubbed and recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Server/PlayerData.h"
#include "../LBBNet/Server/Survival.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/Liquids.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace std;
namespace fs = std::filesystem;
using survival::Cause;

int serverSocket = -1;
static vector<ClientState*> g_clients;
struct Sent { ClientState* to; int id; int event; };
static vector<Sent> g_sent;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState& to, const vector<uint8_t>& p) {
    // The packet id is one byte here; for EntityEvent (27) the event follows the runtime id (varuint64: 1 byte for ids < 128).
    g_sent.push_back({&to, p.empty() ? -1 : int(p[0]), p.size() > 2 ? int(p[2]) : -1});
}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}
// Config is the real one; these switch the options through a properties file.
static struct { bool damage = true, pvp = true, keep = false; } g_cfg;
static string g_cfgFile;
static void applyCfg() {
    ofstream(g_cfgFile) << "damage=" << (g_cfg.damage ? "true" : "false") << "\npvp=" << (g_cfg.pvp ? "true" : "false")
                        << "\nkeep-inventory=" << (g_cfg.keep ? "true" : "false") << "\n";
    loadConfig(g_cfgFile);
}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)
static bool nearEq(float a, float b, float eps = 0.01f) { return fabsf(a - b) < eps; }

constexpr int kX = 1000, kZ = 1000, kFloor = 100;      // a stone plate high above the terrain
constexpr float kEye = 1.62f;

static int32_t liquidHash(const char* name) { return computeBlockHash(name, {{"liquid_depth", BlockStateValue::ofInt(0)}}); }
static void setBlock(int x, int y, int z, const char* name) {
    const string n = name;
    if (n == "minecraft:water" || n == "minecraft:lava") recordBlockEdit(x, y, z, n, liquidHash(name));
    else recordBlockEdit(x, y, z, n);
}
static void clearBox() {
    for (int x = kX - 4; x <= kX + 4; x++) for (int z = kZ - 4; z <= kZ + 4; z++) {
        setBlock(x, kFloor, z, "minecraft:stone");
        for (int y = kFloor + 1; y <= kFloor + 40; y++) setBlock(x, y, z, "minecraft:air");
    }
}

static ClientState g_p[4];
static int g_next = 0;
static void newTest() { for (auto& c : g_p) c.spawned = false; g_clients.clear(); clearBox(); }
static ClientState& player(int32_t mode = gm::Survival) {
    ClientState& p = g_p[g_next++ % 4];
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.entityId = 2 + g_next; p.displayName = "P" + to_string(g_next);
    p.gameMode = mode;
    p.posX = kX + 0.5f; p.posY = kFloor + 1 + kEye; p.posZ = kZ + 0.5f;
    p.vit.food = 17; p.vit.saturation = 0;               // no natural healing, no starvation: damage counts stay exact
    p.vit.sentHealth = 20; p.vit.sentFood = 17;
    g_clients.clear();
    for (int i = 0; i < 4; i++) if (g_p[i].spawned) g_clients.push_back(&g_p[i]);
    return p;
}
static void ticks(int n) { for (int i = 0; i < n; i++) survival::tickOnce(); }
static void giveSlot(ClientState::ItemStackSlot& s, const char* name, int count) { s.name = name; s.count = uint16_t(count); }

// Moves the player's eyes in 0.9 steps from `fromY` to `toY` (feet heights), then one standing tick.
static void fall(ClientState& p, float fromFeet, float toFeet) {
    p.posY = fromFeet + kEye;
    survival::onMove(p);
    float y = fromFeet;
    while (y > toFeet) { y = fmaxf(toFeet, y - 0.9f); p.posY = y + kEye; survival::onMove(p); }
    p.posY = toFeet + kEye; survival::onMove(p);         // standing: the landing
}

static void testConfig(const fs::path& dir) {
    CHECK(survival::damageEnabled() && survival::pvpEnabled() && !getConfig().keepInventory);
    auto write = [&](const char* text) { ofstream(dir / "t.properties") << text; };
    write("damage=false\n"); loadConfig((dir / "t.properties").string());
    CHECK(!survival::damageEnabled() && !survival::pvpEnabled());
    write("damage=true\npvp=off\n"); loadConfig((dir / "t.properties").string());
    CHECK(survival::damageEnabled() && !survival::pvpEnabled());
    write("damage=maybe\npvp=maybe\nkeep-inventory=maybe\n"); loadConfig((dir / "t.properties").string());
    CHECK(survival::damageEnabled() && survival::pvpEnabled() && !getConfig().keepInventory);   // typos leave vanilla rules
    write("keep-inventory=true\n"); loadConfig((dir / "t.properties").string());
    CHECK(getConfig().keepInventory);
    write("keep-inventory=false\nmotd=x\n"); loadConfig((dir / "t.properties").string());
    CHECK(survival::damageEnabled() && survival::pvpEnabled() && !getConfig().keepInventory);
    ifstream f(dir / "fresh.properties");
    loadConfig((dir / "fresh.properties").string());                   // written with defaults
    ifstream g(dir / "fresh.properties");
    string text((istreambuf_iterator<char>(g)), {});
    CHECK(text.find("damage=true") != string::npos && text.find("pvp=true") != string::npos && text.find("keep-inventory=false") != string::npos);
}

static void testArmor() {
    newTest();
    ClientState& p = player();
    CHECK(nearEq(survival::armorDefense(p), 0));
    giveSlot(p.armorItems[0], "minecraft:leather_helmet", 1); giveSlot(p.armorItems[1], "minecraft:leather_chestplate", 1);
    giveSlot(p.armorItems[2], "minecraft:leather_leggings", 1); giveSlot(p.armorItems[3], "minecraft:leather_boots", 1);
    CHECK(nearEq(survival::armorDefense(p), 7));
    giveSlot(p.armorItems[0], "minecraft:iron_helmet", 1); giveSlot(p.armorItems[1], "minecraft:iron_chestplate", 1);
    giveSlot(p.armorItems[2], "minecraft:iron_leggings", 1); giveSlot(p.armorItems[3], "minecraft:iron_boots", 1);
    CHECK(nearEq(survival::armorDefense(p), 15));
    CHECK(nearEq(survival::reduceForArmor(10, 15, 0), 6.0f));
    float t = 0;
    giveSlot(p.armorItems[0], "minecraft:netherite_helmet", 1); giveSlot(p.armorItems[1], "minecraft:diamond_chestplate", 1);
    giveSlot(p.armorItems[2], "minecraft:diamond_leggings", 1); giveSlot(p.armorItems[3], "minecraft:diamond_boots", 1);
    CHECK(nearEq(survival::armorDefense(p, &t), 20) && nearEq(t, 9));
    CHECK(nearEq(survival::reduceForArmor(10, 20, 9), 10.0f * (1.0f - (20.0f - 10.0f / 4.25f) / 25.0f)));
    CHECK(nearEq(survival::reduceForArmor(5, 0, 0), 5.0f));
    giveSlot(p.armorItems[0], "minecraft:mymod_crown", 1);             // unknown armor: logged, worth nothing
    giveSlot(p.armorItems[1], "minecraft:elytra", 1); giveSlot(p.armorItems[2], "", 0); giveSlot(p.armorItems[3], "", 0);
    CHECK(nearEq(survival::armorDefense(p), 0));
}

static void testFall() {
    newTest();
    clearBox();
    ClientState& p = player();
    const float feet = kFloor + 1;
    fall(p, feet + 10, feet);
    CHECK(nearEq(p.vit.health, 13));                                     // ceil(10 - 3)
    ticks(15);
    fall(p, feet + 3, feet);                                           // 3 blocks: nothing
    fall(p, feet + 3.5f, feet);                                        // a bit more than 3: 1
    CHECK(nearEq(p.vit.health, 12));
    // Armor does not help against a fall.
    p.vit.health = 20; ticks(15);
    for (int i = 0; i < 4; i++) giveSlot(p.armorItems[i], i == 0 ? "minecraft:diamond_helmet" : i == 1 ? "minecraft:diamond_chestplate" : i == 2 ? "minecraft:diamond_leggings" : "minecraft:diamond_boots", 1);
    fall(p, feet + 8, feet);
    CHECK(nearEq(p.vit.health, 15));
    // Water breaks the fall.
    clearBox();
    ClientState& q = player();
    setBlock(kX, kFloor + 1, kZ, "minecraft:water");
    fall(q, feet + 20, feet);
    CHECK(nearEq(q.vit.health, 20));
    // Landing on hay: a fifth of the damage.
    clearBox(); setBlock(kX, kFloor, kZ, "minecraft:hay_block");
    ClientState& r = player();
    fall(r, feet + 18, feet);
    CHECK(nearEq(r.vit.health, 20 - ceilf(15.0f * 0.2f)));
    // A teleport (a jump of 40 blocks in one input) is not a fall.
    clearBox();
    ClientState& s = player();
    s.posY = feet + 60 + kEye; survival::onMove(s);
    s.posY = feet + kEye; survival::onMove(s); s.posY = feet + kEye; survival::onMove(s);
    CHECK(nearEq(s.vit.health, 20));
    // Creative, spectator and a lobby with damage off are never hurt.
    ClientState& c = player(gm::Creative);
    fall(c, feet + 30, feet);
    CHECK(nearEq(c.vit.health, 20));
    g_cfg.damage = false; applyCfg();
    ClientState& l = player();
    fall(l, feet + 30, feet);
    CHECK(nearEq(l.vit.health, 20) && !l.vit.dead);
    g_cfg.damage = true; applyCfg();
    // Spawn grace.
    ClientState& g = player();
    g.vit.graceTicks = 60;
    fall(g, feet + 12, feet);
    CHECK(nearEq(g.vit.health, 20));
}

static void testDrowning() {
    newTest();
    clearBox();
    ClientState& p = player();
    for (int y = kFloor + 1; y <= kFloor + 3; y++) setBlock(kX, y, kZ, "minecraft:water");
    ticks(100);
    CHECK(p.vit.airSupply == 200 && nearEq(p.vit.health, 20));
    ticks(220);                                                        // 320 ticks under water: the first 2 damage
    CHECK(nearEq(p.vit.health, 18));
    ticks(20);
    CHECK(nearEq(p.vit.health, 16));
    for (int y = kFloor + 1; y <= kFloor + 3; y++) setBlock(kX, y, kZ, "minecraft:air");
    ticks(80);
    CHECK(p.vit.airSupply == 300);
    CHECK(nearEq(p.vit.health, 16));
    // Creative players do not drown.
    for (int y = kFloor + 1; y <= kFloor + 3; y++) setBlock(kX, y, kZ, "minecraft:water");
    ClientState& c = player(gm::Creative);
    ticks(400);
    CHECK(nearEq(c.vit.health, 20) && c.vit.airSupply == 300);
}

static void testLavaAndFire() {
    newTest();
    clearBox();
    ClientState& p = player();
    setBlock(kX, kFloor + 1, kZ, "minecraft:lava");
    ticks(1);
    CHECK(nearEq(p.vit.health, 16) && p.vit.fireTicks > 0);
    ticks(10);
    CHECK(nearEq(p.vit.health, 12));                                     // 4 every half second
    ticks(40);
    CHECK(p.vit.dead && nearEq(p.vit.health, 0));
    // Armor does not stop lava (vanilla: fire and lava bypass armor).
    // Water puts a burning player out.
    clearBox();
    ClientState& b = player();
    b.vit.fireTicks = 100;
    setBlock(kX, kFloor + 1, kZ, "minecraft:water");
    ticks(1);
    CHECK(b.vit.fireTicks == 0);
    // Burning: one damage a second until it burns out.
    clearBox();
    ClientState& f = player();
    f.vit.fireTicks = 60;
    ticks(61);
    CHECK(nearEq(f.vit.health, 17) && f.vit.fireTicks == 0);
    // Standing in a fire block.
    clearBox(); setBlock(kX, kFloor + 1, kZ, "minecraft:fire");
    ClientState& fb = player();
    ticks(1);
    CHECK(nearEq(fb.vit.health, 19) && fb.vit.fireTicks >= 100);
    // Creative players do not burn.
    ClientState& c = player(gm::Creative);
    ticks(30);
    CHECK(nearEq(c.vit.health, 20) && c.vit.fireTicks == 0);
}

static void testSuffocationAndVoid() {
    newTest();
    clearBox();
    ClientState& p = player();
    setBlock(kX, kFloor + 2, kZ, "minecraft:stone");                   // at the eyes (feet at 101, eyes at 102.62)
    ticks(21);
    CHECK(nearEq(p.vit.health, 17));
    clearBox();
    ClientState& g = player();
    setBlock(kX, kFloor + 2, kZ, "minecraft:glass");
    ticks(40);
    CHECK(nearEq(g.vit.health, 20));
    clearBox();
    ClientState& s = player();                                         // a half slab at the head does not suffocate
    setBlock(kX, kFloor + 2, kZ, "minecraft:stone_block_slab");
    ticks(40);
    CHECK(nearEq(s.vit.health, 20));

    // The void is not stopped by the invulnerability frames or the spawn grace period.
    ClientState& v = player();
    v.vit.graceTicks = 60; v.vit.hurtTicks = 10; v.vit.lastDamage = 20;
    CHECK(nearEq(survival::hurt(v, Cause::Void, 4.0f), 4.0f) && nearEq(v.vit.health, 16));
    CHECK(nearEq(survival::hurt(v, Cause::Void, 4.0f), 4.0f) && nearEq(v.vit.health, 12));
    ClientState& c = player(gm::Creative);
    CHECK(nearEq(survival::hurt(c, Cause::Void, 4.0f), 0) && nearEq(c.vit.health, 20));
}

static void testHunger() {
    newTest();
    // Starving stops at half a heart on Normal.
    ClientState& p = player();
    p.vit.food = 0; p.vit.saturation = 0;
    ticks(80);
    CHECK(nearEq(p.vit.health, 19));
    ticks(80 * 30);
    CHECK(nearEq(p.vit.health, 1) && !p.vit.dead);
    // Slow healing from 18 food.
    ClientState& s = player();
    s.vit.food = 19; s.vit.saturation = 0; s.vit.health = 10;
    ticks(80);
    CHECK(nearEq(s.vit.health, 11));
    ticks(80);
    CHECK(nearEq(s.vit.health, 12));
    CHECK(s.vit.food < 19);                                            // healing costs hunger
    // Fast healing with full food and saturation.
    ClientState& f = player();
    f.vit.food = 20; f.vit.saturation = 5; f.vit.health = 10;
    ticks(10);
    CHECK(f.vit.health > 10.5f && f.vit.health < 11.5f);
    ticks(2000);
    CHECK(f.vit.health > 13.0f && f.vit.food >= 0);                    // fast healing, then slow healing while food lasts
    // Sprinting and jumping tire the player.
    clearBox();
    ClientState& r = player();
    r.vit.food = 20; r.vit.saturation = 0;
    r.isSprinting = true;
    survival::onMove(r);
    for (int i = 0; i < 100; i++) { r.posX += 0.4f; survival::onMove(r); }     // 40 blocks
    CHECK(r.vit.exhaustion > 3.9f || r.vit.food < 20);
    ticks(1);
    CHECK(r.vit.food == 19);
    const float before = r.vit.exhaustion;
    survival::onJump(r);
    CHECK(nearEq(r.vit.exhaustion, before + 0.2f));
    r.isSprinting = false;
    survival::onJump(r);
    CHECK(nearEq(r.vit.exhaustion, before + 0.25f));
    // Creative players and a lobby with damage off keep their food.
    ClientState& c = player(gm::Creative);
    c.vit.food = 20; c.vit.exhaustion = 30;
    ticks(5);
    CHECK(c.vit.food == 20);
    g_cfg.damage = false; applyCfg();
    ClientState& l = player();
    l.vit.food = 20; l.vit.exhaustion = 30;
    ticks(5);
    CHECK(l.vit.food == 20);
    g_cfg.damage = true; applyCfg();
}

static void testEating() {
    newTest();
    ClientState& p = player();
    p.vit.food = 10; p.vit.saturation = 0;
    giveSlot(p.mainInventory[0], "minecraft:bread", 3);
    p.selectedHotbarSlot = 0;
    CHECK(survival::handleConsume(p));
    CHECK(p.vit.food == 15 && nearEq(p.vit.saturation, 6.0f) && p.mainInventory[0].count == 2);
    p.vit.food = 20;
    CHECK(survival::handleConsume(p) && p.mainInventory[0].count == 2);     // full: not eaten
    giveSlot(p.mainInventory[1], "minecraft:golden_apple", 1);
    p.selectedHotbarSlot = 1;
    CHECK(survival::handleConsume(p) && p.mainInventory[1].count == 0);     // always edible
    giveSlot(p.mainInventory[2], "minecraft:mushroom_stew", 1);
    p.selectedHotbarSlot = 2; p.vit.food = 5;
    CHECK(survival::handleConsume(p) && p.vit.food == 11);
    bool bowl = false;
    for (auto& s : p.mainInventory) if (s.name == "minecraft:bowl" && s.count == 1) bowl = true;
    CHECK(bowl);
    giveSlot(p.mainInventory[3], "minecraft:stone", 1);
    p.selectedHotbarSlot = 3;
    CHECK(!survival::handleConsume(p));                                     // not food
    survival::Food f;
    CHECK(survival::foodValue("minecraft:cooked_beef", f) && f.nutrition == 8 && nearEq(f.saturation, 12.8f));
    CHECK(!survival::foodValue("minecraft:diamond", f));
}

static void testDeath() {
    newTest();
    ClientState& p = player();
    giveSlot(p.mainInventory[0], "minecraft:stone", 10); giveSlot(p.mainInventory[5], "minecraft:apple", 2);
    giveSlot(p.armorItems[0], "minecraft:iron_helmet", 1); giveSlot(p.offhandItem, "minecraft:bread", 1);
    ClientState& watcher = player();
    (void)watcher;
    const size_t items = saveDroppedItems().list.size();
    g_sent.clear();
    survival::kill(p);
    CHECK(p.vit.dead && nearEq(p.vit.health, 0));
    CHECK(saveDroppedItems().list.size() == items + 4);
    for (auto& s : p.mainInventory) CHECK(s.count == 0);
    CHECK(p.armorItems[0].count == 0 && p.offhandItem.count == 0);
    bool death = false, message = false, health = false, otherSawIt = false;
    for (const Sent& s : g_sent) {
        if (s.to == &p && s.id == 27 && s.event == 3) death = true;
        if (s.id == 9) message = true;
        if (s.to == &p && s.id == 29) health = true;
        if (s.to != &p && s.id == 27) otherSawIt = true;
    }
    CHECK(death && message && health && otherSawIt);
    CHECK(nearEq(survival::hurt(p, Cause::Fall, 5), 0));                      // nothing happens to the dead
    survival::kill(p);
    ticks(50);
    CHECK(p.vit.dead);
    survival::revive(p);
    CHECK(!p.vit.dead && nearEq(p.vit.health, 20) && p.vit.food == 20 && p.vit.graceTicks > 0 && p.vit.fireTicks == 0);

    // keep-inventory.
    g_cfg.keep = true; applyCfg();
    ClientState& k = player();
    giveSlot(k.mainInventory[0], "minecraft:stone", 10);
    const size_t before = saveDroppedItems().list.size();
    survival::kill(k);
    CHECK(k.vit.dead && k.mainInventory[0].count == 10 && saveDroppedItems().list.size() == before);
    g_cfg.keep = false; applyCfg();

    // /kill works in creative and with damage switched off; ordinary damage does not.
    ClientState& c = player(gm::Creative);
    survival::kill(c);
    CHECK(c.vit.dead);
    g_cfg.damage = false; applyCfg();
    ClientState& l = player();
    CHECK(nearEq(survival::hurt(l, Cause::Lava, 4.0f), 0));
    survival::kill(l);
    CHECK(l.vit.dead);
    g_cfg.damage = true; applyCfg();
}

static void testFrames() {
    newTest();
    ClientState& p = player();
    CHECK(nearEq(survival::hurt(p, Cause::Lava, 4.0f), 4.0f));
    CHECK(nearEq(survival::hurt(p, Cause::Lava, 4.0f), 0));                    // the same hit again within half a second
    CHECK(nearEq(survival::hurt(p, Cause::Lava, 6.0f), 2.0f));                 // a stronger one counts by the difference
    CHECK(nearEq(p.vit.health, 14));
    ticks(10);
    CHECK(nearEq(survival::hurt(p, Cause::Lava, 4.0f), 4.0f));
}

static void testPvp() {
    newTest();
    clearBox();
    ClientState& a = player();
    ClientState& v = player();
    v.posX = a.posX + 2.0f;
    giveSlot(a.mainInventory[0], "minecraft:diamond_sword", 1); a.selectedHotbarSlot = 0;
    CHECK(survival::handleAttack(a, uint64_t(v.entityId)));
    CHECK(nearEq(v.vit.health, 12));                                        // Bedrock diamond sword: 8
    ticks(10);
    for (int i = 0; i < 4; i++) giveSlot(v.armorItems[i], i == 0 ? "minecraft:iron_helmet" : i == 1 ? "minecraft:iron_chestplate" : i == 2 ? "minecraft:iron_leggings" : "minecraft:iron_boots", 1);
    v.vit.health = 20;
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20 - survival::reduceForArmor(8, 15, 0), 0.05f));     // armor works against hits
    ticks(10); v.vit.health = 20;
    a.vit.fallDistance = 2;                                                  // a critical hit
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20 - survival::reduceForArmor(12, 15, 0), 0.05f));
    ticks(10); v.vit.health = 20; a.vit.fallDistance = 0;
    // pvp=false, damage=false.
    g_cfg.pvp = false; applyCfg();
    CHECK(survival::handleAttack(a, uint64_t(v.entityId)) && nearEq(v.vit.health, 20));
    g_cfg.pvp = true; applyCfg(); g_cfg.damage = false; applyCfg();
    CHECK(survival::handleAttack(a, uint64_t(v.entityId)) && nearEq(v.vit.health, 20));
    g_cfg.damage = true; applyCfg();
    // Out of reach, creative victim, spectator attacker, other dimension, not a player.
    v.posX = a.posX + 20.0f;
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20));
    v.posX = a.posX + 2.0f; v.gameMode = gm::Creative;
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20));
    v.gameMode = gm::Survival; a.gameMode = gm::Spectator;
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20));
    a.gameMode = gm::Survival; v.dimension = kNether;
    survival::handleAttack(a, uint64_t(v.entityId));
    CHECK(nearEq(v.vit.health, 20));
    v.dimension = kOverworld;
    CHECK(!survival::handleAttack(a, 99999));
    CHECK(survival::handleAttack(a, uint64_t(a.entityId)) == false);        // not yourself
    CHECK(nearEq(survival::weaponDamage("minecraft:stone_axe"), 5) && nearEq(survival::weaponDamage("minecraft:wooden_sword"), 5) &&
          nearEq(survival::weaponDamage("minecraft:apple"), 1) && nearEq(survival::weaponDamage("minecraft:netherite_sword"), 9));
}

static void testSaving(const fs::path& dir) {
    fs::create_directories(dir / "players");
    initPlayerData(dir.string());
    ClientState s;
    s.xuid = "2535400000000001"; s.displayName = "Saver";
    loadPlayerData(s);
    CHECK(nearEq(s.vit.health, 20) && s.vit.food == 20);
    s.spawned = true; s.receivedAuthInput = true; s.posX = 5; s.posY = 70; s.posZ = 5;
    s.vit.health = 7; s.vit.food = 12; s.vit.saturation = 3;
    s.xpLevel = 12; s.xpPoints = 5;
    savePlayerData(s);
    ClientState t;
    t.xuid = s.xuid; t.displayName = "Saver";
    loadPlayerData(t);
    CHECK(nearEq(t.vit.health, 7) && t.vit.food == 12 && nearEq(t.vit.saturation, 3) && t.hasSavedPosition);
    CHECK(t.xpLevel == 12 && t.xpPoints == 5);          // experience is saved with the player
    // Left on the death screen: back alive at the spawn, in the Overworld.
    s.vit.dead = true; s.vit.health = 0; s.dimension = kNether;
    savePlayerData(s);
    ClientState u;
    u.xuid = s.xuid; u.displayName = "Saver";
    loadPlayerData(u);
    CHECK(!u.vit.dead && nearEq(u.vit.health, 20) && u.vit.food == 20 && !u.hasSavedPosition && u.dimension == kOverworld);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_survival_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    g_cfgFile = (dir / "cfg.properties").string();
    loadBlockEdits(dir.string());
    liquid::load(dir.string());
    testConfig(dir);
    testArmor();
    testFall();
    testDrowning();
    testLavaAndFire();
    testSuffocationAndVoid();
    testHunger();
    testEating();
    testDeath();
    testFrames();
    testPvp();
    testSaving(dir / "world");
    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "survival tests passed\n", failures);
    return failures != 0;
}
