// Status effects, potions (drunk, splash, lingering, tipped arrows), mobs, enchantments and the creative menu's
// enchanted books. No network: packet ids are recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/BlockDrops.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/CreativeItemData.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Server/Effects.h"
#include "../LBBNet/Server/ItemRules.h"
#include "../LBBNet/Server/PlayerData.h"
#include "../LBBNet/Server/Survival.h"
#include "../LBBNet/World/Mobs.h"
#include "../LBBNet/World/Projectiles.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

using namespace std;
namespace fs = std::filesystem;
typedef ClientState::ItemStackSlot Slot;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static vector<pair<ClientState*, int>> g_sent;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState& to, const vector<uint8_t>& p) { size_t o = 0; g_sent.push_back({&to, int(readVarInt(p, o))}); }
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static fs::path g_dir;
static void config(const char* text) {
    ofstream(g_dir / "server.properties") << text;
    loadConfig((g_dir / "server.properties").string());
}
static ClientState g_a, g_v;
static void setup(ClientState& p, const char* name, int id, float x) {
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.playerDataLoaded = true; p.effectsSynced = true;
    p.entityId = id; p.displayName = name; p.xuid = to_string(1000 + id); p.gameMode = gm::Survival;
    p.posX = x; p.posY = 101 + 1.62f; p.posZ = 500.5f;
    p.sentChunks.insert({int(x) / 16, 31});
}
static void reset() {
    config("damage=true\npvp=true\n");
    projectiles::forgetAll();
    mobs::removeAll();
    setup(g_a, "A", 2, 500.5f); setup(g_v, "V", 3, 502.5f);
    g_clients = {&g_a, &g_v};
    g_sent.clear();
}
static void run(int n) { for (int i = 0; i < n; i++) { projectiles::tick(); effects::tickWorld(); survival::tickOnce(); } }
static int sent(ClientState& to, int id) { int n = 0; for (auto& p : g_sent) if (p.first == &to && p.second == id) n++; return n; }
static Slot stack(const char* name, uint32_t aux = 0, vector<itemrules::Ench> e = {}) {
    Slot s; s.name = name; s.aux = aux; s.count = 1;
    if (!e.empty()) itemrules::setEnchants(s.nbt, e);
    return s;
}

static void testPotions() {
    for (uint32_t aux = 5; aux <= 46; aux++) CHECK(!effects::potionEffects(aux).empty());
    CHECK(effects::potionEffects(0).empty() && effects::potionEffects(999).empty());
    CHECK(effects::idByName("minecraft:speed") == effects::Speed && effects::idByName("19") == effects::Poison && !effects::idByName("x"));

    reset();
    g_a.mainInventory[0] = stack("minecraft:potion", 14);                    // swiftness
    CHECK(survival::handleConsume(g_a));
    CHECK(effects::level(g_a, effects::Speed) == 1 && g_a.mainInventory[0].name == "minecraft:glass_bottle");
    CHECK(sent(g_a, 28) == 1 && sent(g_a, 29) >= 1 && fabsf(g_a.sentSpeed - 0.12f) < 0.001f);
    g_a.effects[0].ticks = 2;
    run(3);
    CHECK(g_a.effects.empty() && sent(g_a, 28) == 2 && g_a.sentSpeed < 0);

    reset();                                                                 // poison stops at half a heart
    effects::add(g_a, effects::Poison, 1, 2000);
    run(600);
    CHECK(g_a.vit.health >= 1.0f && g_a.vit.health < 3.0f && !g_a.vit.dead);
    g_a.mainInventory[0] = stack("minecraft:milk_bucket");
    CHECK(survival::handleConsume(g_a) && g_a.effects.empty() && g_a.mainInventory[0].name == "minecraft:bucket");

    reset();
    effects::add(g_a, effects::FireResistance, 0, 100);
    CHECK(survival::hurt(g_a, survival::Cause::Lava, 4) == 0);
    effects::add(g_a, effects::Resistance, 1, 100);
    CHECK(fabsf(survival::hurt(g_a, survival::Cause::Fall, 10) - 6) < 0.01f);

    reset();
    g_a.mainInventory[0] = stack("minecraft:golden_apple");
    CHECK(survival::handleConsume(g_a) && g_a.absorption == 4 && effects::level(g_a, effects::Regeneration) == 2);
    survival::hurt(g_a, survival::Cause::Fall, 3);
    CHECK(g_a.vit.health == 20 && g_a.absorption == 1);
    effects::add(g_a, effects::HealthBoost, 0, 100);
    CHECK(g_a.vit.maxHealth == 24);
}

static void testSplashAndArrows() {
    reset();
    effects::splash(kOverworld, 500.5f, 101.0f, 500.5f, 31, g_a.entityId, nullptr);      // strength
    CHECK(effects::level(g_a, effects::Strength) == 1);
    g_a.mainInventory[0] = stack("minecraft:iron_sword");
    survival::handleAttack(g_a, 3);
    CHECK(fabsf(g_v.vit.health - (20 - (7 * 1.3f + 1))) < 0.05f);

    reset();                                                                 // harming
    effects::splash(kOverworld, 500.5f, 101.0f, 500.5f, 23, g_a.entityId, &g_v);
    CHECK(g_v.vit.health == 14);

    reset();                                                                 // pvp off: only the thrower is harmed
    config("damage=true\npvp=false\n");
    effects::splash(kOverworld, 501.5f, 101.7f, 500.5f, 25, g_a.entityId, nullptr);
    CHECK(effects::level(g_a, effects::Poison) == 1 && effects::level(g_v, effects::Poison) == 0);
    reset();                                                                 // lobby without damage: good effects only
    config("damage=false\n");
    effects::splash(kOverworld, 501.5f, 101.7f, 500.5f, 25, g_a.entityId, nullptr);
    effects::splash(kOverworld, 501.5f, 101.7f, 500.5f, 14, g_a.entityId, nullptr);
    CHECK(!effects::level(g_v, effects::Poison) && effects::level(g_v, effects::Speed) == 1);

    reset();                                                                 // lingering cloud
    effects::cloud(kOverworld, 502.5f, 101.0f, 500.5f, 28, g_a.entityId);
    run(20);
    CHECK(effects::cloudCount() == 1 && effects::level(g_v, effects::Regeneration) == 1);
    run(700);
    CHECK(effects::cloudCount() == 0);

    reset();                                                                 // tipped arrow (data = potion + 1)
    projectiles::Launch l;
    l.x = 500.5f; l.y = 102.0f; l.z = 497.5f; l.vz = 1.5f;
    l.item = stack("minecraft:arrow", 27); l.ownerEntityId = g_v.entityId;
    g_v.posX = 520; g_clients = {&g_a, &g_v};
    projectiles::launch(l);
    run(5);
    CHECK(g_a.vit.health < 20 && effects::level(g_a, effects::Poison) == 1);
}

static void testMobs() {
    reset();
    const int64_t pig = mobs::spawn("minecraft:pig", kOverworld, 510.5f, 101, 500.5f, 0, 10);
    const int64_t zombie = mobs::spawn("minecraft:zombie", kOverworld, 511.5f, 101, 500.5f, 0, 10);
    CHECK(pig && zombie);
    if (!pig || !zombie) return;
    g_a.isOperator = true;
    const float p = mobs::find(pig)->health, z = mobs::find(zombie)->health;
    mobs::find(zombie)->health = z - 10;
    effects::splash(kOverworld, 511.0f, 101.9f, 500.5f, 23, g_a.entityId, nullptr);       // harming heals the undead
    CHECK(mobs::find(pig)->health < p && mobs::find(zombie)->health > z - 10);

    g_a.isOperator = false;                                                  // lobby protection: visitors cannot harm mobs
    config("damage=true\npvp=true\nlobby-protection=true\n");
    mobs::find(pig)->health = p; mobs::find(pig)->hurtTicks = 0;
    effects::splash(kOverworld, 511.0f, 101.9f, 500.5f, 23, g_a.entityId, nullptr);
    CHECK(mobs::find(pig)->health == p);
}

static void testEnchantments() {
    reset();                                                                 // the creative menu has every book
    set<pair<int, int>> books;
    for (const auto& e : creativeMenuEntries()) {
        if (string(e.item->name) != "minecraft:enchanted_book") continue;
        const string nbt(reinterpret_cast<const char*>(kCreativeNbtBlob + e.item->nbtOffset), e.item->nbtLen);
        for (const auto& en : itemrules::enchants(nbt)) books.insert({en.id, en.lvl});
    }
    for (const auto& d : itemrules::allEnchants())
        for (int lvl = 1; lvl <= d.maxLevel; lvl++)
            if (!books.count({d.id, lvl})) { printf("no book for %s %d\n", d.name, lvl); failures++; }

    reset();
    for (int i = 0; i < 4; i++) g_v.armorItems[i] = stack(i == 0 ? "minecraft:leather_helmet" : "minecraft:leather_boots", 0, {{0, 4}});
    CHECK(fabsf(survival::hurt(g_v, survival::Cause::Fall, 10) - 3.6f) < 0.01f);          // 16 points: 64% less

    reset();
    g_a.mainInventory[0] = stack("minecraft:iron_sword", 0, {{9, 4}, {13, 2}});           // Sharpness IV, Fire Aspect II
    survival::handleAttack(g_a, 3);
    CHECK(g_v.vit.health == 8 && g_v.vit.fireTicks == 160);

    vector<BlockDrop> drops;
    const Slot silk = stack("minecraft:iron_pickaxe", 0, {{16, 1}});
    blockDrops("minecraft:stone", defaultBlockHash("minecraft:stone"), drops, &silk);
    CHECK(drops.size() == 1 && drops[0].item == "minecraft:stone");
}

static void testSaving() {
    reset();
    initPlayerData(g_dir.string());
    effects::add(g_a, effects::NightVision, 0, 1234);
    g_a.absorption = 3;
    savePlayerData(g_a);
    setup(g_a, "A", 2, 500.5f);
    loadPlayerData(g_a);
    CHECK(effects::level(g_a, effects::NightVision) == 1 && g_a.effects[0].ticks == 1234 && g_a.absorption == 3);
}

int main() {
    g_dir = fs::temp_directory_path() / "lbcore_test_effects";
    fs::remove_all(g_dir); fs::create_directories(g_dir);
    config("");
    loadBlockEdits(g_dir.string());
    for (int x = 490; x <= 525; x++) for (int z = 490; z <= 510; z++) recordBlockEdit(x, 100, z, "minecraft:stone");
    testPotions();
    testSplashAndArrows();
    testMobs();
    testEnchantments();
    testSaving();
    fs::remove_all(g_dir);
    if (failures) { printf("%d checks failed\n", failures); return 1; }
    printf("effect tests passed\n");
    return 0;
}
