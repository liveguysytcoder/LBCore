// Anvil, grindstone, loom and enchanting table: the item rules (NBT, durability, enchantment table), the workstation rules
// as pure functions, and the screens (requests built byte by byte). No network: packets are stubbed and recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/CreativeItemData.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/ItemStackRequestPacket.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Server/Crafting.h"
#include "../LBBNet/Server/Experience.h"
#include "../LBBNet/Server/ItemRules.h"
#include "../LBBNet/Server/Workstations.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/Server/Workbench.h"
#include "../LBNet/Server/Clients.h"
#include <cstdio>
#include <map>
#include <set>

using namespace std;
using namespace itemrules;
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

static Slot item(const string& name, int count = 1, int damage = 0) {
    Slot s;
    ResolvedItem ri;
    if (!resolveItemName(name, 0, ri)) { printf("unknown item %s\n", name.c_str()); failures++; return s; }
    s.name = ri.name; s.aux = ri.aux; s.blockRuntimeId = ri.blockRuntimeId; s.nbt = ri.nbt; s.count = uint16_t(count);
    if (damage) setDamage(s, damage);
    return s;
}
static Slot withEnch(Slot s, vector<Ench> e) { setEnchants(s.nbt, e); return s; }
static int lvl(const Slot& s, int id) { for (const Ench& e : enchants(s.nbt)) if (e.id == id) return e.lvl; return 0; }

static void testNbtAndTables() {
    // NBT edits keep everything else
    Slot s = item("minecraft:diamond_sword");
    setDamage(s, 100);
    setNbtInt(s.nbt, "RepairCost", 3);
    setCustomName(s.nbt, "Excalibur");
    setEnchants(s.nbt, {{9, 3}, {17, 2}});
    CHECK(damageOf(s) == 100 && nbtInt(s.nbt, "RepairCost") == 3 && customName(s.nbt) == "Excalibur");
    CHECK(enchants(s.nbt).size() == 2 && lvl(s, 9) == 3 && lvl(s, 17) == 2);
    setCustomName(s.nbt, "");
    setDamage(s, 0);
    CHECK(customName(s.nbt).empty() && damageOf(s) == 0 && nbtInt(s.nbt, "RepairCost") == 3 && enchants(s.nbt).size() == 2);
    setEnchants(s.nbt, {});
    setNbtInt(s.nbt, "RepairCost", 0);
    CHECK(s.nbt.empty());                                     // an empty compound is no NBT at all
    string junk = "garbage";
    setNbtInt(junk, "RepairCost", 5);
    CHECK(junk == "garbage");                                 // a damaged blob is never "repaired" into something else

    // banner layers keep the banner's own tags
    Slot b = item("minecraft:banner");
    setBannerLayers(b.nbt, {{1, "cr"}, {15, "bs"}});
    CHECK(bannerLayers(b.nbt).size() == 2 && bannerLayers(b.nbt)[1].pattern == "bs" && nbtInt(b.nbt, "Type", -1) == 0);

    // durability
    CHECK(maxDurability("minecraft:diamond_sword") == 1561 && maxDurability("minecraft:iron_helmet") == 165);
    CHECK(maxDurability("minecraft:netherite_boots") == 481 && maxDurability("minecraft:bow") == 384 && maxDurability("minecraft:stick") == 0);
    CHECK(maxDurability("minecraft:wooden_pickaxe") == 59 && maxDurability("minecraft:turtle_helmet") == 275);
    CHECK(isRepairMaterial("minecraft:diamond_sword", "minecraft:diamond") && !isRepairMaterial("minecraft:diamond_sword", "minecraft:iron_ingot"));
    CHECK(isRepairMaterial("minecraft:wooden_axe", "minecraft:birch_planks") && isRepairMaterial("minecraft:stone_axe", "minecraft:cobblestone"));
    CHECK(isRepairMaterial("minecraft:chainmail_helmet", "minecraft:iron_ingot") && isRepairMaterial("minecraft:elytra", "minecraft:phantom_membrane"));

    // every enchantment of the game's own creative menu is in the table, with the same highest level
    {
        map<int, int> top;
        for (size_t i = 0; i < kCreativeItemCount; i++) {
            const CreativeItemDef& d = kCreativeItems[i];
            if (string(d.name) != "minecraft:enchanted_book" || d.nbtLen == 0) continue;
            const string nbt(reinterpret_cast<const char*>(kCreativeNbtBlob + d.nbtOffset), d.nbtLen);
            for (const Ench& e : enchants(nbt)) top[e.id] = max(top[e.id], e.lvl);
        }
        CHECK(top.size() >= 40);
        for (const auto& kv : top) {
            const EnchDef* d = enchDef(kv.first);
            CHECK(d != nullptr);
            if (d) CHECK(d->maxLevel == kv.second);
            if (d && d->maxLevel != kv.second) printf("   enchantment %d: table %d, creative menu %d\n", kv.first, d->maxLevel, kv.second);
        }
    }

    // which item takes which enchantment
    CHECK(canEnchant(9, "minecraft:diamond_sword") && canEnchant(9, "minecraft:iron_axe") && !canEnchant(9, "minecraft:diamond_pickaxe"));
    CHECK(canEnchant(15, "minecraft:iron_pickaxe") && canEnchant(15, "minecraft:shears") && !canEnchant(15, "minecraft:diamond_sword"));
    CHECK(canEnchant(0, "minecraft:iron_helmet") && !canEnchant(0, "minecraft:bow") && canEnchant(2, "minecraft:iron_boots") && !canEnchant(2, "minecraft:iron_helmet"));
    CHECK(canEnchant(17, "minecraft:bow") && canEnchant(17, "minecraft:elytra") && !canEnchant(17, "minecraft:stick") && canEnchant(26, "minecraft:fishing_rod"));
    CHECK(canEnchant(19, "minecraft:bow") && canEnchant(33, "minecraft:crossbow") && canEnchant(29, "minecraft:trident") && canEnchant(23, "minecraft:fishing_rod"));
    CHECK(!compatible(0, 3) && !compatible(9, 10) && !compatible(16, 18) && !compatible(22, 26) && !compatible(30, 31) && !compatible(33, 34));
    CHECK(compatible(0, 2) && compatible(9, 12) && compatible(16, 17) && compatible(26, 17));
    CHECK(dyeColor("minecraft:black_dye") == 0 && dyeColor("minecraft:white_dye") == 15 && dyeColor("minecraft:red_dye") == 1 && dyeColor("minecraft:stick") == -1);
    for (int i = 0; i < 16; i++) CHECK(itemIdForName(string("minecraft:") + colorNames()[i] + "_dye") != 0);
}

static void testAnvil() {
    using namespace workbench;
    // repair with material: a quarter of the maximum per item, one level each
    Slot pick = item("minecraft:diamond_pickaxe", 1, 800);
    AnvilResult r = anvil(pick, item("minecraft:diamond", 3), "", false);
    CHECK(r.ok && damageOf(r.result) == 0 && r.rightUsed == 3 && r.levelCost == 3);                  // 390 + 390 + the last 20
    r = anvil(item("minecraft:diamond_pickaxe", 1, 100), item("minecraft:diamond", 3), "", false);
    CHECK(r.ok && damageOf(r.result) == 0 && r.rightUsed == 1 && r.levelCost == 1 && nbtInt(r.result.nbt, "RepairCost") == 1);
    r = anvil(item("minecraft:diamond_pickaxe", 1, 800), item("minecraft:diamond", 1), "", false);
    CHECK(r.ok && damageOf(r.result) == 410 && r.rightUsed == 1 && r.levelCost == 1);
    CHECK(!anvil(item("minecraft:diamond_pickaxe"), item("minecraft:diamond"), "", false).ok);          // undamaged: nothing to repair
    CHECK(!anvil(item("minecraft:diamond_pickaxe", 1, 50), item("minecraft:iron_ingot"), "", false).ok); // wrong material
    CHECK(!anvil(item("minecraft:stick"), item("minecraft:stick"), "", false).ok);

    // two of the same tool: durabilities add up plus 12 %
    r = anvil(item("minecraft:iron_sword", 1, 200), item("minecraft:iron_sword", 1, 200), "", false);
    CHECK(r.ok && damageOf(r.result) == 250 - (50 + 50 + 30) && r.levelCost == 2);
    CHECK(!anvil(item("minecraft:iron_sword", 1, 10), item("minecraft:iron_axe", 1, 10), "", false).ok);

    // enchanted book on a sword: unbreaking III = uncommon (2) halved for a book = 1 x 3
    Slot book = withEnch(item("minecraft:enchanted_book"), {{17, 3}});
    r = anvil(item("minecraft:diamond_sword"), book, "", false);
    CHECK(r.ok && lvl(r.result, 17) == 3 && r.levelCost == 3 && r.rightUsed == 1 && nbtInt(r.result.nbt, "RepairCost") == 1);
    // sharpness V book (common, 1x5, books keep 1) on a sword that has smite: incompatible -> refused
    Slot smiteSword = withEnch(item("minecraft:diamond_sword"), {{10, 2}});
    CHECK(!anvil(smiteSword, withEnch(item("minecraft:enchanted_book"), {{9, 5}}), "", false).ok);
    // sharpness on a pickaxe: not allowed
    CHECK(!anvil(item("minecraft:diamond_pickaxe"), withEnch(item("minecraft:enchanted_book"), {{9, 5}}), "", false).ok);
    // same level twice makes the next level, never above the maximum
    r = anvil(withEnch(item("minecraft:diamond_sword"), {{9, 2}}), withEnch(item("minecraft:enchanted_book"), {{9, 2}}), "", false);
    CHECK(r.ok && lvl(r.result, 9) == 3);
    r = anvil(withEnch(item("minecraft:diamond_sword"), {{9, 5}}), withEnch(item("minecraft:enchanted_book"), {{9, 5}}), "", false);
    CHECK(r.ok && lvl(r.result, 9) == 5);
    r = anvil(withEnch(item("minecraft:enchanted_book"), {{17, 1}}), withEnch(item("minecraft:enchanted_book"), {{17, 1}}), "", false);
    CHECK(r.ok && lvl(r.result, 17) == 2 && r.result.name == "minecraft:enchanted_book");
    // a plain book takes nothing
    CHECK(!anvil(item("minecraft:book"), book, "", false).ok);
    // incompatible enchantment costs a level each even when something else applies
    r = anvil(withEnch(item("minecraft:diamond_sword"), {{10, 1}}), withEnch(item("minecraft:enchanted_book"), {{9, 1}, {17, 1}}), "", false);
    CHECK(r.ok && lvl(r.result, 17) == 1 && lvl(r.result, 9) == 0 && lvl(r.result, 10) == 1 && r.levelCost == 2);   // 1 for the clash + 1 for unbreaking I

    // renaming: one level, the penalty does not grow when nothing else was done
    r = anvil(item("minecraft:stick"), Slot(), "Magic Wand", false);
    CHECK(r.ok && customName(r.result.nbt) == "Magic Wand" && r.levelCost == 1 && nbtInt(r.result.nbt, "RepairCost") == 0);
    CHECK(!anvil(item("minecraft:stick"), Slot(), "", false).ok);                                   // no name, no change
    CHECK(!anvil(item("minecraft:diamond_sword"), Slot(), "Diamond Sword", false).ok);              // the pre-filled name is not a rename
    Slot named = item("minecraft:stick"); setCustomName(named.nbt, "Old");
    r = anvil(named, Slot(), "", false);
    CHECK(r.ok && customName(r.result.nbt).empty());                                                // an empty name takes the name off
    r = anvil(item("minecraft:stick", 16), Slot(), "Bundle", false);
    CHECK(r.ok && r.result.count == 16);
    CHECK(cleanName("  a\tb\n  ") == "ab" && cleanName(string(80, 'x')).size() == 50 && cleanName("   ").empty());
    CHECK(defaultName("minecraft:diamond_sword") == "Diamond Sword");

    // prior work: 2^n - 1 grows, 40 levels is too much outside creative
    Slot worn = item("minecraft:diamond_sword");
    setNbtInt(worn.nbt, "RepairCost", 31);
    r = anvil(worn, book, "", false);
    CHECK(r.ok && r.levelCost == 34 && nbtInt(r.result.nbt, "RepairCost") == 63);                   // 31 prior work + 3
    setNbtInt(worn.nbt, "RepairCost", 63);
    r = anvil(worn, book, "", false);
    CHECK(!r.ok && r.tooExpensive);
    r = anvil(worn, book, "", true);
    CHECK(r.ok && r.levelCost == 0 && nbtInt(r.result.nbt, "RepairCost") == 127);
    worn = item("minecraft:diamond_sword"); setNbtInt(worn.nbt, "RepairCost", 31);
    r = anvil(worn, Slot(), "Renamed", false);
    CHECK(r.ok && r.levelCost == 32);                                                               // rename alone: 31 + 1
    setNbtInt(worn.nbt, "RepairCost", 63);
    r = anvil(worn, Slot(), "Renamed", false);
    CHECK(r.ok && r.levelCost == 39);                                                               // rename alone is capped at 39
}

static void testGrindstone() {
    using namespace workbench;
    Slot sword = withEnch(item("minecraft:diamond_sword", 1, 300), {{9, 3}, {17, 2}, {27, 1}});
    setNbtInt(sword.nbt, "RepairCost", 7);
    GrindResult g = grindstone(sword, Slot(), 5);
    CHECK(g.ok && lvl(g.result, 9) == 0 && lvl(g.result, 17) == 0 && lvl(g.result, 27) == 1);        // the curse stays
    CHECK(nbtInt(g.result.nbt, "RepairCost") == 0 && damageOf(g.result) == 300);
    // sharpness III = 23, unbreaking II = 13 -> 36 -> half 18 -> 18 .. 35
    CHECK(g.xp >= 18 && g.xp <= 35);
    for (unsigned roll = 0; roll < 40; roll++) { GrindResult h = grindstone(sword, Slot(), roll); CHECK(h.xp >= 18 && h.xp <= 35); }

    Slot eb = withEnch(item("minecraft:enchanted_book"), {{26, 1}});
    g = grindstone(Slot(), eb, 0);
    CHECK(g.ok && g.result.name == "minecraft:book" && g.result.nbt.empty() && g.xp >= 13);
    g = grindstone(withEnch(item("minecraft:enchanted_book"), {{28, 1}}), Slot(), 0);
    CHECK(!g.ok);                                                                                      // only a curse on it: nothing to take off

    // two damaged items of one kind: durabilities add up plus 5 %
    g = grindstone(item("minecraft:iron_pickaxe", 1, 200), item("minecraft:iron_pickaxe", 1, 200), 0);
    CHECK(g.ok && damageOf(g.result) == 250 - (50 + 50 + 12) && g.xp == 0);
    CHECK(!grindstone(item("minecraft:iron_pickaxe", 1, 20), item("minecraft:iron_axe", 1, 20), 0).ok);
    CHECK(!grindstone(item("minecraft:stick"), item("minecraft:stick"), 0).ok);                       // not damageable
    CHECK(!grindstone(item("minecraft:iron_pickaxe", 1, 20), Slot(), 0).ok);                          // nothing to remove
    CHECK(!grindstone(Slot(), Slot(), 0).ok);
    CHECK(!grindstone(item("minecraft:iron_sword", 2), Slot(), 0).ok);
    // both enchanted: the result carries no enchantment but both inputs pay XP
    g = grindstone(withEnch(item("minecraft:iron_sword", 1, 10), {{9, 1}}), withEnch(item("minecraft:iron_sword", 1, 10), {{10, 1}}), 0);
    CHECK(g.ok && enchants(g.result.nbt).empty() && g.xp >= 3);
}

static void testLoom() {
    using namespace workbench;
    Slot banner = item("minecraft:banner");
    Slot red = item("minecraft:red_dye", 4);
    LoomResult l = loom(banner, red, Slot(), "cr");
    CHECK(l.ok && bannerLayers(l.result.nbt).size() == 1 && bannerLayers(l.result.nbt)[0].color == 1 && bannerLayers(l.result.nbt)[0].pattern == "cr");
    CHECK(l.result.name == banner.name && l.result.aux == banner.aux && l.result.count == 1);
    Slot six = banner;
    for (int i = 0; i < 6; i++) { LoomResult x = loom(six, red, Slot(), "bs"); CHECK(x.ok || i == 6); if (x.ok) { six = x.result; six.count = 1; } }
    CHECK(bannerLayers(six.nbt).size() == 6 && !loom(six, red, Slot(), "ts").ok);
    CHECK(!loom(banner, item("minecraft:stick"), Slot(), "cr").ok && !loom(banner, red, Slot(), "nonsense").ok && !loom(item("minecraft:stick"), red, Slot(), "cr").ok);
    CHECK(!loom(banner, red, Slot(), "cre").ok);                                                         // a special design needs its pattern item
    CHECK(loom(banner, red, item("minecraft:creeper_banner_pattern"), "cre").ok);
    CHECK(!loom(banner, red, item("minecraft:flower_banner_pattern"), "cre").ok);
    CHECK(isKnownPattern("bs") && isKnownPattern("flo") && !isKnownPattern(""));
}

static void testEnchantOptions() {
    using namespace workbench;
    Slot sword = item("minecraft:diamond_sword");
    auto a = enchantOptions(sword, 15, 12345), b = enchantOptions(sword, 15, 12345);
    CHECK(!a.empty() && a.size() == b.size() && a[0].cost == b[0].cost && a[0].enchants.size() == b[0].enchants.size());     // same seed, same options
    CHECK(a.size() == 3 && a[2].cost >= 30 && a[0].cost <= 15 + 5);
    CHECK(enchantOptions(sword, 0, 7).size() >= 1 && enchantOptions(sword, 0, 7).back().cost <= 30);
    CHECK(enchantOptions(item("minecraft:stick"), 15, 1).empty());                                       // not enchantable
    CHECK(enchantOptions(withEnch(sword, {{9, 1}}), 15, 1).empty());                                     // already enchanted
    CHECK(!enchantOptions(item("minecraft:book"), 15, 99).empty() && enchantOptions(withEnch(item("minecraft:enchanted_book"), {{9, 1}}), 15, 99).empty());
    // every option, for many seeds and items, is a legal set of enchantments
    const char* items[] = {"minecraft:diamond_sword", "minecraft:iron_pickaxe", "minecraft:golden_helmet", "minecraft:iron_boots", "minecraft:bow",
                           "minecraft:crossbow", "minecraft:trident", "minecraft:fishing_rod", "minecraft:book", "minecraft:wooden_axe", "minecraft:leather_leggings"};
    int options = 0, illegal = 0, multi = 0;
    for (const char* name : items)
        for (uint32_t seed = 1; seed <= 300; seed++)
            for (int shelves : {0, 7, 15})
                for (const EnchantOption& o : enchantOptions(item(name), shelves, seed * 2654435761u)) {
                    options++;
                    if (o.enchants.size() > 1) multi++;
                    for (const Ench& e : o.enchants) {
                        const EnchDef* d = enchDef(e.id);
                        if (!d || d->treasure || e.lvl < 1 || e.lvl > d->maxLevel || (string(name) != "minecraft:book" && !canEnchant(e.id, name))) illegal++;
                        for (const Ench& f : o.enchants) if (e.id != f.id && !compatible(e.id, f.id)) illegal++;
                    }
                    if (o.cost < 1 || o.cost > 60 || o.name.empty() || o.slot < 0 || o.slot > 2) illegal++;
                }
    CHECK(options > 1000 && illegal == 0 && multi > 0);
    // applying: a book turns into an enchanted book
    Slot eb = enchanted(item("minecraft:book"), {{17, 2}});
    CHECK(eb.name == "minecraft:enchanted_book" && lvl(eb, 17) == 2 && itemIdForName(eb.name) != 0);
    CHECK(lvl(enchanted(sword, {{9, 2}}), 9) == 2);
}


// ---------------------------------------------------------------- the screens, with whole requests built byte by byte
static ClientState& fresh() {
    static ClientState p;
    p = ClientState();
    p.spawned = true; p.displayName = "T"; p.gameMode = gm::Survival;
    p.posX = 1000.5f; p.posY = 120.0f; p.posZ = 1000.5f;
    g_clients.assign(1, &p);
    g_sent.clear();
    return p;
}
static void slotInfo(vector<uint8_t>& b, uint8_t container, uint8_t slot, int32_t netId) {
    writeUByte(b, container); writeBool(b, false); writeUByte(b, slot);
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(uint32_t(netId) >> (8 * i)));
}
static vector<uint8_t> request(const function<void(vector<uint8_t>&, int&)>& actions, const vector<string>& filters = {}) {
    vector<uint8_t> body; int n = 0;
    actions(body, n);
    vector<uint8_t> p = {0x93, 0x01};
    writeVarInt(p, 1);
    writeZigZag32(p, -2);
    writeVarInt(p, uint32_t(n));
    p.insert(p.end(), body.begin(), body.end());
    writeVarInt(p, uint32_t(filters.size()));
    for (const string& f : filters) writeString(p, f);
    for (int i = 0; i < 4; i++) p.push_back(0xff);
    return p;
}
static void actOptional(vector<uint8_t>& b, int& n, int filterIdx) { writeVarInt(b, 13); writeUByte(b, 15); writeVarInt(b, 0); writeInt(b, filterIdx); n++; }
static void actGrind(vector<uint8_t>& b, int& n) { writeVarInt(b, 14); writeUByte(b, 16); writeVarInt(b, 0); writeZigZag32(b, 0); n++; }
static void actLoom(vector<uint8_t>& b, int& n, const string& pat) { writeVarInt(b, 15); writeUByte(b, 17); writeString(b, pat); writeUByte(b, 1); n++; }
static void actCraft(vector<uint8_t>& b, int& n, uint32_t id) { writeVarInt(b, 10); writeUByte(b, 12); writeVarInt(b, id); writeUByte(b, 1); n++; }
static void actConsume(vector<uint8_t>& b, int& n, int count, uint8_t c, uint8_t sl) { writeVarInt(b, 5); writeUByte(b, 5); writeUByte(b, uint8_t(count)); slotInfo(b, c, sl, 1); n++; }
static void actTake(vector<uint8_t>& b, int& n, int count, uint8_t sc, uint8_t ss, uint8_t dc, uint8_t ds) {
    writeVarInt(b, 0); writeUByte(b, 0); writeUByte(b, uint8_t(count)); slotInfo(b, sc, ss, 1); slotInfo(b, dc, ds, 0); n++;
}
static void run(ClientState& p, const vector<uint8_t>& pkt) { handleItemStackRequest(-1, sockaddr_in{}, p, pkt, 2); }
static bool lastResponseOk() {
    for (auto it = g_sent.rbegin(); it != g_sent.rend(); ++it) if (it->second.size() > 3 && it->second[0] == 0x94 && it->second[1] == 0x01) return it->second[3] == 0;
    return false;
}
static bool sentPacket(uint8_t id0, uint8_t id1) {      // a packet with this (varuint) id was queued
    for (const auto& m : g_sent) if (m.second.size() >= 2 && m.second[0] == id0 && m.second[1] == id1) return true;
    return false;
}
static Slot stk(const string& name, int count = 1, int damage = 0) { Slot s = item(name, count, damage); s.stackNetworkId = 1; return s; }
static void openAt(ClientState& p, uint8_t station, const char* block) {
    recordBlockEdit(1001, 119, 1000, block);
    crafting::openStation(-1, sockaddr_in{}, p, station, 1001, 119, 1000);
}
static int invCount(const ClientState& p, const char* name) { int n = 0; for (const Slot& s : p.mainInventory) if (s.name == name) n += s.count; return n; }

static void testAnvilScreen() {
    ClientState& p = fresh();
    CHECK(crafting::stationForBlock("minecraft:anvil") == crafting::kStationAnvil && crafting::stationForBlock("minecraft:damaged_anvil") == crafting::kStationAnvil);
    CHECK(crafting::stationForBlock("minecraft:enchanting_table") == crafting::kStationEnchant && crafting::stationForBlock("minecraft:grindstone") == crafting::kStationGrindstone);
    CHECK(crafting::stationForBlock("minecraft:loom") == crafting::kStationLoom && crafting::stationForBlock("minecraft:stonecutter_block") == crafting::kStationStonecutter && crafting::stationForBlock("minecraft:dirt") == 0);
    openAt(p, crafting::kStationAnvil, "minecraft:anvil");
    CHECK(sentPacket(46, 7));                                                    // ContainerOpen, window 7
    p.xpLevel = 5;
    p.stationSlot[0] = stk("minecraft:diamond_pickaxe", 1, 800);
    p.stationSlot[1] = stk("minecraft:diamond", 3);
    // repair: nothing is paid when the player cannot afford it
    p.xpLevel = 2;
    run(p, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, -1); actConsume(b, n, 1, 0, 1); actConsume(b, n, 3, 1, 2); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(!lastResponseOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 3 && p.xpLevel == 2 && p.cursorItem.count == 0);
    p.xpLevel = 5;
    run(p, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, -1); actConsume(b, n, 1, 0, 1); actConsume(b, n, 3, 1, 2); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(lastResponseOk());
    CHECK(p.cursorItem.name == "minecraft:diamond_pickaxe" && damageOf(p.cursorItem) == 0 && nbtInt(p.cursorItem.nbt, "RepairCost") == 1);
    CHECK(p.stationSlot[0].count == 0 && p.stationSlot[1].count == 0 && p.xpLevel == 2);              // 3 levels, the three diamonds
    CHECK(!p.craftOutputPending || p.pendingCreatedOutput.count == 0);
    for (const Slot& m : p.mainInventory) CHECK(m.count == 0);                                       // the client's Consume was not applied twice

    // rename through the request's text list
    ClientState& q = fresh();
    openAt(q, crafting::kStationAnvil, "minecraft:anvil");
    q.xpLevel = 3;
    q.stationSlot[0] = stk("minecraft:stick", 1);
    run(q, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, 0); actConsume(b, n, 1, 0, 1); actTake(b, n, 1, 60, 50, 59, 0); }, {"Magic Wand"}));
    CHECK(lastResponseOk() && customName(q.cursorItem.nbt) == "Magic Wand" && q.xpLevel == 2 && q.stationSlot[0].count == 0);
    // nothing to do (no name given): refused, nothing changes
    ClientState& r = fresh();
    openAt(r, crafting::kStationAnvil, "minecraft:anvil");
    r.xpLevel = 3;
    r.stationSlot[0] = stk("minecraft:stick", 1);
    run(r, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, -1); actConsume(b, n, 1, 0, 1); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(!lastResponseOk() && r.stationSlot[0].count == 1 && r.xpLevel == 3);
    // creative: free
    ClientState& c = fresh();
    c.gameMode = gm::Creative;
    openAt(c, crafting::kStationAnvil, "minecraft:anvil");
    c.stationSlot[0] = stk("minecraft:stick", 1);
    run(c, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, 0); actConsume(b, n, 1, 0, 1); actTake(b, n, 1, 60, 50, 59, 0); }, {"Free"}));
    CHECK(lastResponseOk() && c.xpLevel == 0 && customName(c.cursorItem.nbt) == "Free");
    // a second craft before the first result was taken is refused
    ClientState& d = fresh();
    openAt(d, crafting::kStationAnvil, "minecraft:anvil");
    d.xpLevel = 10;
    d.stationSlot[0] = stk("minecraft:stick", 1);
    run(d, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, 0); }, {"A"}));
    CHECK(lastResponseOk() && d.pendingCreatedOutput.count == 1);
    d.stationSlot[0] = stk("minecraft:stick", 1);
    run(d, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, 0); }, {"B"}));
    CHECK(!lastResponseOk() && d.stationSlot[0].count == 1 && customName(d.pendingCreatedOutput.nbt) == "A");
    // closing the screen gives everything back
    crafting::returnItems(d, false);
    CHECK(invCount(d, "minecraft:stick") == 2 && d.craftStation == 0);
    // the anvil is not open: a request for it changes nothing
    ClientState& e = fresh();
    e.xpLevel = 10;
    e.stationSlot[0] = stk("minecraft:stick", 1);
    run(e, request([](vector<uint8_t>& b, int& n) { actOptional(b, n, 0); }, {"X"}));
    CHECK(!lastResponseOk() && e.stationSlot[0].count == 1 && e.xpLevel == 10);
}

static void testGrindstoneScreen() {
    ClientState& p = fresh();
    openAt(p, crafting::kStationGrindstone, "minecraft:grindstone");
    CHECK(sentPacket(46, 9));
    p.stationSlot[0] = stk("minecraft:diamond_sword", 1, 300);
    setEnchants(p.stationSlot[0].nbt, {{9, 3}, {17, 2}});
    run(p, request([](vector<uint8_t>& b, int& n) { actGrind(b, n); actConsume(b, n, 1, 50, 16); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(lastResponseOk() && p.cursorItem.name == "minecraft:diamond_sword" && enchants(p.cursorItem.nbt).empty() && damageOf(p.cursorItem) == 300);
    CHECK(p.stationSlot[0].count == 0);
    // nothing to grind: refused
    ClientState& q = fresh();
    openAt(q, crafting::kStationGrindstone, "minecraft:grindstone");
    q.stationSlot[0] = stk("minecraft:stick", 1);
    run(q, request([](vector<uint8_t>& b, int& n) { actGrind(b, n); actConsume(b, n, 1, 50, 16); }));
    CHECK(!lastResponseOk() && q.stationSlot[0].count == 1);
}

static void testLoomScreen() {
    ClientState& p = fresh();
    openAt(p, crafting::kStationLoom, "minecraft:loom");
    CHECK(sentPacket(46, 10));
    p.stationSlot[0] = stk("minecraft:banner", 2);
    p.stationSlot[1] = stk("minecraft:red_dye", 2);
    run(p, request([](vector<uint8_t>& b, int& n) { actLoom(b, n, "cr"); actConsume(b, n, 1, 41, 9); actConsume(b, n, 1, 42, 10); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(lastResponseOk() && p.cursorItem.name == "minecraft:banner" && bannerLayers(p.cursorItem.nbt).size() == 1);
    CHECK(p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    run(p, request([](vector<uint8_t>& b, int& n) { actLoom(b, n, "madeup"); actConsume(b, n, 1, 41, 9); }));
    CHECK(!lastResponseOk() && p.stationSlot[0].count == 1 && p.stationSlot[1].count == 1);
    // the pattern item is kept
    p.stationSlot[0] = stk("minecraft:banner", 1); p.stationSlot[1] = stk("minecraft:black_dye", 1); p.stationSlot[2] = stk("minecraft:creeper_banner_pattern", 1);
    p.cursorItem = Slot();
    run(p, request([](vector<uint8_t>& b, int& n) { actLoom(b, n, "cre"); actConsume(b, n, 1, 41, 9); actConsume(b, n, 1, 42, 10); actTake(b, n, 1, 60, 50, 59, 0); }));
    CHECK(lastResponseOk() && p.stationSlot[2].count == 1 && bannerLayers(p.cursorItem.nbt).back().pattern == "cre");
}

static void testEnchantScreen() {
    ClientState& p = fresh();
    for (int dx : {-2, 2}) for (int dz = -2; dz <= 2; dz++) { recordBlockEdit(1001 + dx, 119, 1000 + dz, "minecraft:bookshelf"); recordBlockEdit(1001 + dx, 120, 1000 + dz, "minecraft:bookshelf"); }
    for (int dz : {-2, 2}) for (int dx = -1; dx <= 1; dx++) { recordBlockEdit(1001 + dx, 119, 1000 + dz, "minecraft:bookshelf"); recordBlockEdit(1001 + dx, 120, 1000 + dz, "minecraft:bookshelf"); }
    openAt(p, crafting::kStationEnchant, "minecraft:enchanting_table");
    CHECK(sentPacket(46, 8));
    CHECK(workstation::countBookshelves(p.dimension, 1001, 119, 1000) == 15);
    // a small room: three shelves in a row, one block between table and shelves hides all three (vanilla's rule)
    for (int dz = -1; dz <= 1; dz++) recordBlockEdit(2003, 119, 2000 + dz, "minecraft:bookshelf");
    CHECK(workstation::countBookshelves(p.dimension, 2001, 119, 2000) == 3);
    recordBlockEdit(2002, 119, 2000, "minecraft:stone");
    CHECK(workstation::countBookshelves(p.dimension, 2001, 119, 2000) == 0);
    recordBlockEdit(2002, 119, 2000, "minecraft:air");
    recordBlockEdit(2003, 120, 2000, "minecraft:bookshelf");
    CHECK(workstation::countBookshelves(p.dimension, 2001, 119, 2000) == 4);                  // the second row counts too

    p.mainInventory[0] = stk("minecraft:diamond_sword", 1);
    p.mainInventory[1] = stk("minecraft:lapis_lazuli", 5);
    p.xpLevel = 30;
    g_sent.clear();
    // the player puts the sword into the table: options are offered
    run(p, request([](vector<uint8_t>& b, int& n) { actTake(b, n, 1, 29, 0, 22, 14); }));
    CHECK(lastResponseOk() && p.stationSlot[0].name == "minecraft:diamond_sword" && !p.enchantOffers.empty() && sentPacket(0x92, 0x01));
    const auto offers = p.enchantOffers;
    for (size_t i = 0; i < offers.size(); i++) CHECK(offers[i].slot == int(i) && !offers[i].enchants.empty() && !offers[i].name.empty());
    run(p, request([](vector<uint8_t>& b, int& n) { actTake(b, n, 5, 29, 1, 23, 15); }));
    CHECK(lastResponseOk() && p.stationSlot[1].count == 5);
    CHECK(p.enchantOffers.size() == offers.size());                                            // putting lapis in does not change the options

    // an option that was never offered
    run(p, request([](vector<uint8_t>& b, int& n) { actCraft(b, n, 1); }));
    CHECK(!lastResponseOk() && enchants(p.stationSlot[0].nbt).empty() && p.xpLevel == 30);
    // pick the second button: 2 levels and 2 lapis, exactly the offered enchantments
    const auto pick = offers.size() > 1 ? offers[1] : offers[0];
    const int slotIdx = pick.slot;
    const uint32_t id = pick.netId;
    p.xpLevel = pick.cost - 1;
    run(p, request([&](vector<uint8_t>& b, int& n) { actCraft(b, n, id); actConsume(b, n, slotIdx + 1, 23, 15); }));
    CHECK(!lastResponseOk() && enchants(p.stationSlot[0].nbt).empty());                         // level requirement not met: nothing happens
    p.xpLevel = 30;
    run(p, request([&](vector<uint8_t>& b, int& n) { actCraft(b, n, id); actConsume(b, n, slotIdx + 1, 23, 15); }));
    CHECK(lastResponseOk());
    const auto done = enchants(p.stationSlot[0].nbt);
    CHECK(done.size() == pick.enchants.size());
    for (size_t i = 0; i < done.size() && i < pick.enchants.size(); i++) CHECK(done[i].id == pick.enchants[i].first && done[i].lvl == pick.enchants[i].second);
    CHECK(p.stationSlot[1].count == 5 - (slotIdx + 1) && p.xpLevel == 30 - (slotIdx + 1));    // not paid twice for the client's Consume
    CHECK(p.enchantOffers.empty());
    // the same option again: the item is enchanted already
    run(p, request([&](vector<uint8_t>& b, int& n) { actCraft(b, n, id); }));
    CHECK(!lastResponseOk() && p.xpLevel == 30 - (slotIdx + 1));
    // taking the item out clears the buttons (an empty list is sent)
    g_sent.clear();
    run(p, request([](vector<uint8_t>& b, int& n) { actTake(b, n, 1, 22, 14, 29, 5); }));
    CHECK(lastResponseOk() && invCount(p, "minecraft:diamond_sword") == 1 && sentPacket(0x92, 0x01));

    // not enough lapis
    ClientState& q = fresh();
    openAt(q, crafting::kStationEnchant, "minecraft:enchanting_table");
    q.xpLevel = 40;
    q.mainInventory[0] = stk("minecraft:iron_pickaxe", 1);
    run(q, request([](vector<uint8_t>& b, int& n) { actTake(b, n, 1, 29, 0, 22, 14); }));
    CHECK(!q.enchantOffers.empty());
    const uint32_t qid = q.enchantOffers.back().netId;
    run(q, request([&](vector<uint8_t>& b, int& n) { actCraft(b, n, qid); }));
    CHECK(!lastResponseOk() && enchants(q.stationSlot[0].nbt).empty() && q.xpLevel == 40);
    // closing returns item and lapis
    crafting::returnItems(q, false);
    CHECK(invCount(q, "minecraft:iron_pickaxe") == 1 && q.enchantOffers.empty());
}

int main() {
    getConfig();
    testNbtAndTables();
    testAnvil();
    testGrindstone();
    testLoom();
    testEnchantOptions();
    testAnvilScreen();
    testGrindstoneScreen();
    testLoomScreen();
    testEnchantScreen();
    if (failures) { printf("%d workstation test(s) FAILED\n", failures); return 1; }
    printf("workstation tests passed\n");
    return 0;
}
