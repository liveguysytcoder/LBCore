// Tools and melee weapons: mining data, drops by tool, durability, enchantments, combat and knockback,
// tilling / stripping / paths with lobby protection, and that the results survive a restart. No network.
#include "../Config/Config.h"
#include "../LBBNet/Packets/BlockBreakEffects.h"
#include "../LBBNet/Packets/BlockDrops.h"
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/Packets/CreativeItemData.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemUse.h"
#include "../LBBNet/Server/ItemRules.h"
#include "../LBBNet/Server/Survival.h"
#include "../LBBNet/Server/ToolRules.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace std;
namespace fs = std::filesystem;

void applyBlockAction(ClientState& state, int32_t actionType, int32_t bx, int32_t by, int32_t bz, int32_t face);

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

typedef ClientState::ItemStackSlot Slot;
static Slot stack(const char* name, vector<itemrules::Ench> ench = {}) {
    Slot s; s.name = name; s.count = 1;
    if (!ench.empty()) itemrules::setEnchants(s.nbt, ench);
    return s;
}
static int sent(ClientState& to, int id) { int n = 0; for (auto& p : g_sent) if (p.first == &to && p.second == id) n++; return n; }
static vector<BlockDrop> drops(const string& block, const Slot& tool) {
    vector<BlockDrop> out;
    blockDrops(block, defaultBlockHash(block), out, &tool);
    return out;
}
static bool only(const vector<BlockDrop>& d, const char* item, int count) { return d.size() == 1 && d[0].item == item && d[0].count == count; }
static int alwaysSave(int) { return 1; }
static int neverSave(int) { return 0; }

static void testMining() {
    using toolrules::breakTicks;
    CHECK(breakTicks("minecraft:stone", "", 0) == 150);                              // 7.5 s by hand
    CHECK(breakTicks("minecraft:stone", "minecraft:wooden_pickaxe", 0) == 23);
    CHECK(breakTicks("minecraft:stone", "minecraft:diamond_pickaxe", 0) == 6);
    CHECK(breakTicks("minecraft:stone", "minecraft:diamond_pickaxe", 5) == 2);        // Efficiency V: speed 8 + 26
    CHECK(breakTicks("minecraft:stone", "minecraft:netherite_axe", 5) == 150);        // wrong tool: no bonus
    CHECK(breakTicks("minecraft:dirt", "minecraft:iron_shovel", 0) == 3);
    CHECK(breakTicks("minecraft:oak_log", "minecraft:stone_axe", 0) == 15);
    CHECK(breakTicks("minecraft:oak_leaves", "minecraft:shears", 0) == 1);
    CHECK(breakTicks("minecraft:web", "minecraft:iron_sword", 0) == 8);
    CHECK(breakTicks("minecraft:obsidian", "minecraft:diamond_pickaxe", 0) == 188);
    CHECK(breakTicks("minecraft:bedrock", "minecraft:netherite_pickaxe", 0) == 1000000);
    CHECK(breakTicks("minecraft:short_grass", "", 0) == 1);
    CHECK(estimateBreakTicks("minecraft:stone", "minecraft:diamond_pickaxe", 5) == 2);
    CHECK(breakTicks("some:unknown_block", "", 0) == 45);                            // logged, still mineable

    CHECK(drops("minecraft:stone", Slot()).empty());
    CHECK(only(drops("minecraft:stone", stack("minecraft:wooden_pickaxe")), "minecraft:cobblestone", 1));
    CHECK(drops("minecraft:iron_ore", stack("minecraft:golden_pickaxe")).empty());
    CHECK(only(drops("minecraft:iron_ore", stack("minecraft:stone_pickaxe")), "minecraft:raw_iron", 1));
    CHECK(drops("minecraft:diamond_ore", stack("minecraft:stone_pickaxe")).empty());
    CHECK(only(drops("minecraft:diamond_ore", stack("minecraft:iron_pickaxe")), "minecraft:diamond", 1));
    CHECK(drops("minecraft:obsidian", stack("minecraft:iron_pickaxe")).empty());
    CHECK(!drops("minecraft:obsidian", stack("minecraft:diamond_pickaxe")).empty());
    CHECK(drops("minecraft:snow", stack("minecraft:iron_pickaxe")).empty());
    CHECK(only(drops("minecraft:snow", stack("minecraft:wooden_shovel")), "minecraft:snowball", 4));
    CHECK(drops("minecraft:oak_leaves", Slot()).empty());
    CHECK(only(drops("minecraft:oak_leaves", stack("minecraft:shears")), "minecraft:oak_leaves", 1));
    CHECK(only(drops("minecraft:tall_grass", stack("minecraft:shears")), "minecraft:short_grass", 2));
    CHECK(drops("minecraft:web", Slot()).empty());
    CHECK(only(drops("minecraft:web", stack("minecraft:iron_sword")), "minecraft:string", 1));
    CHECK(only(drops("minecraft:web", stack("minecraft:shears")), "minecraft:web", 1));
    CHECK(!drops("minecraft:oak_log", Slot()).empty() && !drops("minecraft:dirt", Slot()).empty());

    const Slot fortune = stack("minecraft:iron_pickaxe", {{toolrules::kFortune, 3}});
    int lo = 99, hi = 0, redHi = 0;
    for (int i = 0; i < 400; i++) {
        const int c = drops("minecraft:diamond_ore", fortune)[0].count;
        lo = min(lo, c); hi = max(hi, c);
        redHi = max(redHi, drops("minecraft:redstone_ore", fortune)[0].count);
    }
    CHECK(lo == 1 && hi == 4 && redHi == 8);
}

static void testDurability() {
    Slot p = stack("minecraft:wooden_pickaxe");
    for (int i = 0; i < 58; i++) CHECK(!toolrules::applyWear(p, 1, neverSave));
    CHECK(itemrules::damageOf(p) == 58);
    CHECK(toolrules::applyWear(p, 1, neverSave) && p.count == 0 && p.name.empty());

    Slot u = stack("minecraft:iron_axe", {{toolrules::kUnbreaking, 3}});
    toolrules::applyWear(u, 5, alwaysSave);
    CHECK(itemrules::damageOf(u) == 0);
    toolrules::applyWear(u, 5, neverSave);                       // a roll of 0 is the one that wears
    CHECK(itemrules::damageOf(u) == 5 && toolrules::enchantLevel(u, toolrules::kUnbreaking) == 3);   // enchantment kept

    Slot forever = stack("minecraft:iron_axe");
    itemrules::setNbtInt(forever.nbt, "Unbreakable", 1);
    toolrules::applyWear(forever, 100, neverSave);
    CHECK(itemrules::damageOf(forever) == 0);
    Slot broken = stack("minecraft:iron_axe"); broken.nbt = "\x07garbage";
    toolrules::applyWear(broken, 1, neverSave);                   // damaged NBT: no crash
    CHECK(broken.count == 1);

    CHECK(toolrules::breakWear("minecraft:iron_pickaxe", 1.5f) == 1 && toolrules::breakWear("minecraft:iron_pickaxe", 0) == 0);
    CHECK(toolrules::breakWear("minecraft:iron_sword", 1) == 2 && toolrules::breakWear("minecraft:shears", 0) == 1);
    CHECK(toolrules::breakWear("minecraft:apple", 1) == 0);
    CHECK(toolrules::attackWear("minecraft:iron_sword") == 1 && toolrules::attackWear("minecraft:iron_axe") == 2);
    CHECK(toolrules::attackDamage("minecraft:diamond_sword") == 8 && toolrules::attackDamage("minecraft:netherite_axe") == 8);
    CHECK(toolrules::attackDamage("minecraft:copper_sword") == 6 && toolrules::attackDamage("minecraft:golden_axe") == 4);
    CHECK(toolrules::attackDamage("minecraft:stick") == 1);
}

static ClientState g_a, g_v;
static void setup(ClientState& p, int64_t id, float x) {
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.entityId = id; p.displayName = "P" + to_string(id);
    p.gameMode = gm::Survival; p.isOperator = true;
    p.posX = x; p.posY = 101 + 1.62f; p.posZ = 200.5f;
}

static void testWorld() {
    setup(g_a, 2, 200.5f);
    g_clients = {&g_a};

    // breaking with a tool wears it, the client is told, and it breaks when used up
    g_a.mainInventory[0] = stack("minecraft:wooden_pickaxe");
    recordBlockEdit(202, 101, 200, "minecraft:stone");
    g_sent.clear();
    applyBlockAction(g_a, 0, 202, 101, 200, 1); applyBlockAction(g_a, 2, 202, 101, 200, 1);
    CHECK(itemrules::damageOf(g_a.mainInventory[0]) == 1 && sent(g_a, 50) == 1);
    itemrules::setDamage(g_a.mainInventory[0], 58);
    recordBlockEdit(202, 101, 200, "minecraft:stone");
    applyBlockAction(g_a, 0, 202, 101, 200, 1); applyBlockAction(g_a, 2, 202, 101, 200, 1);
    CHECK(g_a.mainInventory[0].count == 0);

    ItemUseTx tx; tx.actionType = 0; tx.face = 1; tx.hotbarSlot = 0; tx.by = 100; tx.bz = 200;
    tx.clickX = 0.5f; tx.clickY = 1.0f; tx.clickZ = 0.5f;
    auto use = [&](int x) { tx.bx = x; handleItemUse(0, sockaddr_in{}, g_a, tx); };

    // hoe
    g_a.mainInventory[0] = stack("minecraft:iron_hoe");
    recordBlockEdit(201, 100, 200, "minecraft:grass_block");
    use(201);
    CHECK(trueBlockAt(201, 100, 200) == "minecraft:farmland");
    CHECK(trueBlockHashAt(201, 100, 200) == computeBlockHash("minecraft:farmland", {{"moisturized_amount", BlockStateValue::ofInt(0)}}));
    CHECK(itemrules::damageOf(g_a.mainInventory[0]) == 1);
    recordBlockEdit(202, 100, 200, "minecraft:dirt");
    recordBlockEdit(202, 101, 200, "minecraft:stone");            // covered: stays dirt
    use(202);
    CHECK(trueBlockAt(202, 100, 200) == "minecraft:dirt" && itemrules::damageOf(g_a.mainInventory[0]) == 1);

    // shovel
    g_a.mainInventory[0] = stack("minecraft:iron_shovel");
    recordBlockEdit(203, 100, 200, "minecraft:grass_block");
    use(203);
    CHECK(trueBlockAt(203, 100, 200) == "minecraft:grass_path");

    // axe keeps the log's direction
    g_a.mainInventory[0] = stack("minecraft:iron_axe");
    int x = 204;
    for (const char* axis : {"x", "y", "z"}) {
        recordBlockEdit(x, 100, 200, "minecraft:oak_log", computeBlockHash("minecraft:oak_log", {{"pillar_axis", BlockStateValue::ofString(axis)}}));
        use(x);
        CHECK(trueBlockAt(x, 100, 200) == "minecraft:stripped_oak_log");
        CHECK(trueBlockHashAt(x, 100, 200) == computeBlockHash("minecraft:stripped_oak_log", {{"pillar_axis", BlockStateValue::ofString(axis)}}));
        x++;
    }
    const CreativeItemDef* def = creativeItemByName("minecraft:stripped_oak_log");   // the client's own hash for it
    CHECK(def && def->blockRuntimeId == computeBlockHash("minecraft:stripped_oak_log", {{"pillar_axis", BlockStateValue::ofString("y")}}));
    recordBlockEdit(207, 100, 200, "minecraft:mushroom_stem", 12345);
    use(207);
    CHECK(trueBlockAt(207, 100, 200) == "minecraft:mushroom_stem");

    // lobby protection: a visitor can neither mine nor use a tool
    g_a.isOperator = false;
    g_a.mainInventory[0] = stack("minecraft:iron_hoe");
    recordBlockEdit(208, 100, 200, "minecraft:dirt");
    use(208);
    applyBlockAction(g_a, 0, 208, 100, 200, 1); applyBlockAction(g_a, 2, 208, 100, 200, 1);
    CHECK(trueBlockAt(208, 100, 200) == "minecraft:dirt" && itemrules::damageOf(g_a.mainInventory[0]) == 0);
}

static void testCombat() {
    setup(g_a, 2, 200.5f); setup(g_v, 3, 202.5f);
    g_clients = {&g_a, &g_v};
    g_a.mainInventory[0] = stack("minecraft:iron_sword");
    g_sent.clear();
    survival::handleAttack(g_a, 3);
    CHECK(fabsf(g_v.vit.health - 13) < 0.01f && sent(g_v, 40) == 1 && sent(g_a, 40) == 0);
    CHECK(itemrules::damageOf(g_a.mainInventory[0]) == 1);
    survival::handleAttack(g_a, 3);                                // inside the immunity: nothing at all
    CHECK(fabsf(g_v.vit.health - 13) < 0.01f && sent(g_v, 40) == 1 && itemrules::damageOf(g_a.mainInventory[0]) == 1);
    for (int i = 0; i < 10; i++) survival::tickOnce();
    survival::handleAttack(g_a, 3);
    CHECK(sent(g_v, 40) == 2 && itemrules::damageOf(g_a.mainInventory[0]) == 2);
}

static void testSaving(const string& dir) {
    for (auto& m : g_dimensionEdits) m.clear();
    loadBlockEdits(dir);                                           // as after a restart
    CHECK(trueBlockAt(201, 100, 200) == "minecraft:farmland" && trueBlockAt(203, 100, 200) == "minecraft:grass_path");
    CHECK(trueBlockHashAt(204, 100, 200) == computeBlockHash("minecraft:stripped_oak_log", {{"pillar_axis", BlockStateValue::ofString("x")}}));
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_test_tools";
    fs::remove_all(dir); fs::create_directories(dir);
    loadConfig((dir / "t.properties").string());
    loadBlockEdits(dir.string());
    testMining();
    testDurability();
    testWorld();
    testCombat();
    testSaving(dir.string());
    fs::remove_all(dir);
    if (failures) { printf("%d checks failed\n", failures); return 1; }
    printf("tool tests passed\n");
    return 0;
}
