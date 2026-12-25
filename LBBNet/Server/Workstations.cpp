#include "Workstations.h"
#include "Experience.h"
#include "ItemRules.h"
#include "MapNet.h"
#include "Workbench.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/GameMode.h"
#include "../Packets/InventoryContentPacket.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/PlayerInventory.h"
#include "../World/ExperienceOrbs.h"
#include "../World/WorldEdits.h"
#include "../../LBNet/Server/Server.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <random>

using namespace std;

namespace workstation {

namespace {

typedef ClientState::ItemStackSlot Slot;

// The container names (ContainerSlotType) of the screens' own slots, for the item stack response.
constexpr int kAnvilInput = 0, kAnvilMaterial = 1, kEnchantInput = 22, kEnchantMaterial = 23;
constexpr int kGrindInput = 50, kGrindExtra = 51, kLoomBanner = 41, kLoomDye = 42, kLoomPattern = 43;
constexpr int kUiAnvilLeft = 1, kUiAnvilRight = 2, kUiEnchantItem = 14, kUiEnchantLapis = 15, kUiGrindA = 16, kUiGrindB = 17;
constexpr int kCartographyInput = 55, kCartographyExtra = 56, kUiCartographyMap = 12, kUiCartographyExtra = 13;
constexpr int kUiLoomBanner = 9, kUiLoomDye = 10, kUiLoomPattern = 11;

std::atomic<uint32_t> g_nextOptionId{900000};          // far above every recipe network id

uint32_t freshSeed() {
    static mt19937 rng{random_device{}()};
    return uint32_t(rng());
}

void emptyOut(ClientState& s, Slot& slot) {
    clearSlot(slot);
    slot.stackNetworkId = 0;
    (void)s;
}

void takeFrom(ClientState& s, Slot& slot, int n) {
    if (n >= int(slot.count)) { emptyOut(s, slot); return; }
    slot.count = uint16_t(slot.count - n);
    slot.stackNetworkId = s.nextStackNetworkId++;
}

bool blocked(ClientState& s, uint8_t station, const char* what) {
    if (s.craftStation != station) { cout << "[Workstation] " << what << " request but that screen is not open (" << s.displayName << ")\n"; return true; }
    if (s.craftOutputPending && s.pendingCreatedOutput.count > 0) { cout << "[Workstation] " << what << " before the last result was taken -- refused\n"; return true; }
    return false;
}

void putResult(ClientState& s, const Slot& result) {
    s.pendingCreatedOutput = result;
    s.pendingCreatedOutput.stackNetworkId = s.nextStackNetworkId++;
    s.craftOutputPending = true;
}

// The cost in levels is checked and paid last, after everything else is known to work, so a refused craft never costs anything.
bool canPay(const ClientState& s, int levels) { return gm::isCreative(s.gameMode) || s.xpLevel >= levels; }

string signature(const Slot& slot) { return slot.count ? slot.name + "|" + to_string(slot.aux) + "|" + slot.nbt : string(); }

int activation(int id) {      // which list of the option the client expects an enchantment in: 0 worn, 1 held, 2 when hit
    if (id == 5) return 2;
    if (id <= 4 || id == 6 || id == 7 || id == 8 || id == 25 || id == 36 || id == 37) return 0;
    return 1;
}

}  // namespace

// ===============================================================================================================
Outcome anvilCraft(ClientState& s, const string& typedName) {
    Outcome o;
    if (blocked(s, crafting::kStationAnvil, "anvil")) return o;
    Slot& left = s.stationSlot[0];
    Slot& right = s.stationSlot[1];
    const bool creative = gm::isCreative(s.gameMode);
    const workbench::AnvilResult a = workbench::anvil(left, right, typedName, creative);
    if (!a.ok) { cout << "[Workstation] " << s.displayName << "'s anvil slots give no result" << (a.tooExpensive ? " (too expensive)" : "") << " -- refused\n"; return o; }
    if (!canPay(s, a.levelCost)) { cout << "[Workstation] " << s.displayName << " has " << s.xpLevel << " levels, the anvil needs " << a.levelCost << " -- refused\n"; return o; }
    if (a.levelCost > 0 && !experience::spendLevels(s, a.levelCost)) return o;
    emptyOut(s, left);
    if (right.count) takeFrom(s, right, a.rightUsed);
    putResult(s, a.result);
    o.ok = o.producedOutput = true;
    o.consumedSlots = {kUiAnvilLeft, kUiAnvilRight};
    o.touched = {{kAnvilInput, kUiAnvilLeft}, {kAnvilMaterial, kUiAnvilRight}};
    return o;
}

Outcome grindstoneCraft(ClientState& s) {
    Outcome o;
    if (blocked(s, crafting::kStationGrindstone, "grindstone")) return o;
    Slot& a = s.stationSlot[0];
    Slot& b = s.stationSlot[1];
    const workbench::GrindResult g = workbench::grindstone(a, b, unsigned(rand()));
    if (!g.ok) { cout << "[Workstation] " << s.displayName << "'s grindstone slots give no result -- refused\n"; return o; }
    emptyOut(s, a);
    emptyOut(s, b);
    putResult(s, g.result);
    if (g.xp > 0 && s.gameMode != gm::Spectator) {
        DimensionScope scope(s.dimension);
        orbs::spawn(s.dimension, s.posX, s.posY - 1.2f, s.posZ, g.xp);
    }
    o.ok = o.producedOutput = true;
    o.consumedSlots = {kUiGrindA, kUiGrindB};
    o.touched = {{kGrindInput, kUiGrindA}, {kGrindExtra, kUiGrindB}};
    return o;
}

Outcome loomCraft(ClientState& s, const string& pattern, int times) {
    Outcome o;
    if (blocked(s, crafting::kStationLoom, "loom")) return o;
    if (times != 1) { cout << "[Workstation] loom craft count " << times << " -- refused\n"; return o; }
    Slot& banner = s.stationSlot[0];
    Slot& dye = s.stationSlot[1];
    Slot& pat = s.stationSlot[2];
    const workbench::LoomResult l = workbench::loom(banner, dye, pat, pattern);
    if (!l.ok) { cout << "[Workstation] " << s.displayName << "'s loom slots give no result (" << l.error << ") -- refused\n"; return o; }
    takeFrom(s, banner, 1);
    takeFrom(s, dye, 1);                    // the pattern item (flower, creeper ...) is not used up
    putResult(s, l.result);
    o.ok = o.producedOutput = true;
    o.consumedSlots = {kUiLoomBanner, kUiLoomDye};
    o.touched = {{kLoomBanner, kUiLoomBanner}, {kLoomDye, kUiLoomDye}};
    return o;
}

Outcome cartographyCraft(ClientState& s) {
    Outcome o;
    if (s.craftStation != crafting::kStationCartography || (s.craftOutputPending && s.pendingCreatedOutput.count > 0)) {
        cout << "[Cartography] refused: " << (s.craftStation != crafting::kStationCartography ? "the screen is not open" : "the last result was not taken")
             << " (" << s.displayName << ")\n";
        return o;
    }
    Slot& a = s.stationSlot[0];
    Slot& b = s.stationSlot[1];
    const string extra = b.count ? b.name : string();
    auto refuse = [&](const string& why) {
        cout << "[Cartography] refused: " << why << " (slot 12: " << (a.count ? a.name : "empty") << ", slot 13: "
             << (extra.empty() ? "empty" : extra) << ", " << s.displayName << ")\n";
        return o;
    };
    auto plain = [&](const char* name, Slot& out) {
        ResolvedItem item;
        if (!resolveItemName(name, 0, item)) return false;
        out = Slot();
        out.name = item.name;
        out.count = 1;
        return true;
    };

    Slot result;
    bool useExtra = true;
    if (a.count && a.name == "minecraft:paper") {
        if (b.count) return refuse("paper with an additional item (locator maps) is not supported");
        if (!plain("minecraft:empty_map", result)) return refuse("empty_map is not a known item");
        useExtra = false;
    } else {
        if (!a.count || a.name != "minecraft:filled_map") return refuse("there is no filled map");
        const int64_t id = maps::idOf(a);
        if (!id) return refuse("the map has no id");
        const maps::MapInfo* info = maps::find(id);
        const bool locked = (info && info->locked) || itemrules::nbtInt(a.nbt, "map_is_locked") != 0;
        result = a;
        result.count = 1;
        if (extra == "minecraft:empty_map") {
            result.count = 2;
        } else if (extra == "minecraft:paper") {
            if (!info) return refuse("no data for map " + to_string(id));
            if (locked) return refuse("a locked map cannot be zoomed out");
            if (info->scale >= maps::kMaxScale) return refuse("the map is already at the largest scale");
            maps::MapSpec spec = *info;
            spec.scale++;
            spec.id = maps::reserveId();
            if (!spec.id) return refuse("no new map id could be recorded");
            maps::setId(result, spec.id);
            o.newMaps.push_back(spec);
        } else if (extra == "minecraft:glass_pane") {
            if (!info) return refuse("no data for map " + to_string(id));
            if (locked) return refuse("the map is already locked");
            itemrules::setNbtInt(result.nbt, "map_is_locked", 1);
            o.lockMaps.push_back(id);
        } else {
            return refuse("this additional item does nothing");
        }
    }
    takeFrom(s, a, 1);
    o.consumedSlots = {kUiCartographyMap};
    o.touched = {{kCartographyInput, kUiCartographyMap}};
    if (useExtra) {
        takeFrom(s, b, 1);
        o.consumedSlots.push_back(kUiCartographyExtra);
        o.touched.push_back({kCartographyExtra, kUiCartographyExtra});
    }
    putResult(s, result);
    o.ok = o.producedOutput = true;
    return o;
}

Outcome enchantPick(ClientState& s, uint32_t optionNetId) {
    Outcome o;
    if (s.craftStation != crafting::kStationEnchant) { cout << "[Workstation] enchanting request but the table is not open (" << s.displayName << ")\n"; return o; }
    const ClientState::EnchantOffer* offer = nullptr;
    for (const auto& x : s.enchantOffers) if (x.netId == optionNetId) offer = &x;
    if (!offer) { cout << "[Workstation] " << s.displayName << " picked enchantment option " << optionNetId << " which was never offered -- refused\n"; return o; }
    Slot& item = s.stationSlot[0];
    Slot& lapis = s.stationSlot[1];
    const bool creative = gm::isCreative(s.gameMode);
    const int need = offer->slot + 1;
    if (!workbench::isEnchantable(item)) { cout << "[Workstation] the item in the enchanting table cannot be enchanted -- refused\n"; return o; }
    if (!creative) {
        if (lapis.count < need || lapis.name != "minecraft:lapis_lazuli") { cout << "[Workstation] not enough lapis lazuli for option " << offer->slot << " -- refused\n"; return o; }
        if (s.xpLevel < offer->cost) { cout << "[Workstation] " << s.displayName << " has " << s.xpLevel << " levels, the option needs " << offer->cost << " -- refused\n"; return o; }
    }
    vector<itemrules::Ench> list;
    for (const auto& e : offer->enchants) list.push_back({e.first, e.second});
    for (const auto& e : list)       // the item may have changed since the offer; every enchantment must still fit
        if (!(itemrules::isBook(item.name) || itemrules::canEnchant(e.id, item.name))) { cout << "[Workstation] offered enchantment no longer fits the item -- refused\n"; return o; }
    if (!creative && !experience::spendLevels(s, need)) return o;
    const Slot done = workbench::enchanted(item, list);
    item.name = done.name; item.aux = done.aux; item.blockRuntimeId = done.blockRuntimeId; item.nbt = done.nbt;
    item.stackNetworkId = s.nextStackNetworkId++;
    if (!creative) takeFrom(s, lapis, need);
    s.enchantSeed = freshSeed();                // vanilla: a new set of options after every enchantment
    s.enchantOffers.clear();
    s.enchantSig.clear();
    sendInventorySlot(serverSocket, s.addr, s, InventoryWindowId::UI, uint32_t(kUiEnchantItem), item);     // the client cannot know the name/NBT from a response
    o.ok = true;
    o.consumedSlots = {kUiEnchantLapis};
    o.touched = {{kEnchantInput, kUiEnchantItem}, {kEnchantMaterial, kUiEnchantLapis}};
    return o;
}

// ===============================================================================================================
int countBookshelves(int dimension, int32_t x, int32_t y, int32_t z) {
    DimensionScope scope(dimension);
    int n = 0;
    for (int dx = -2; dx <= 2; dx++)
        for (int dz = -2; dz <= 2; dz++) {
            if (abs(dx) < 2 && abs(dz) < 2) continue;
            for (int dy = 0; dy <= 1; dy++) {
                if (trueBlockAt(x + dx, y + dy, z + dz) != "minecraft:bookshelf") continue;
                if (trueBlockAt(x + dx / 2, y + dy, z + dz / 2) != "minecraft:air") continue;
                n++;
            }
        }
    return n > 15 ? 15 : n;
}

static void sendOptions(int sock, sockaddr_in addr, ClientState& s) {
    vector<uint8_t> p;
    writeVarInt(p, 146);                                     // PlayerEnchantOptions
    writeVarInt(p, uint32_t(s.enchantOffers.size()));
    for (const auto& o : s.enchantOffers) {
        writeVarInt(p, uint32_t(o.cost));
        writeInt(p, 0);                                      // slot flags of the item
        vector<pair<int, int>> lists[3];
        for (const auto& e : o.enchants) lists[activation(e.first)].push_back(e);
        for (const auto& l : lists) {
            writeVarInt(p, uint32_t(l.size()));
            for (const auto& e : l) { writeUByte(p, uint8_t(e.first)); writeUByte(p, uint8_t(e.second)); }
        }
        writeString(p, o.name);
        writeVarInt(p, o.netId);
    }
    queueGamePacket(s, p);
    flushGamePackets(sock, addr, s);
}

void afterRequest(int sock, sockaddr_in addr, ClientState& s) {
    if (s.craftStation != crafting::kStationEnchant) return;
    const string sig = signature(s.stationSlot[0]);
    if (sig == s.enchantSig) return;                         // the item did not change: the options stay
    s.enchantSig = sig;
    s.enchantOffers.clear();
    if (s.enchantSeed == 0) s.enchantSeed = freshSeed();
    const int shelves = countBookshelves(s.dimension, s.craftTableX, s.craftTableY, s.craftTableZ);
    for (const workbench::EnchantOption& o : workbench::enchantOptions(s.stationSlot[0], shelves, s.enchantSeed)) {
        ClientState::EnchantOffer x;
        x.netId = g_nextOptionId++;
        x.slot = o.slot; x.cost = o.cost; x.name = o.name;
        for (const auto& e : o.enchants) x.enchants.push_back({e.id, e.lvl});
        s.enchantOffers.push_back(std::move(x));
    }
    sendOptions(sock, addr, s);                              // an empty list clears the buttons when the item is taken out
}

}  // namespace workstation
