#include "Crafting.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/ItemLookup.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/CreativeItemData.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/ReachCheck.h"
#include "../World/ItemEntities.h"
#include "../World/WorldEdits.h"
#include "../../Config/Config.h"
#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <unordered_map>

using namespace std;

namespace crafting {

ClientState::ItemStackSlot recipeResult(const Recipe& r, int times, const std::string& copiedNbt);

namespace {

typedef ClientState::ItemStackSlot Slot;

string hexToBytes(const char* hex) {
    string out;
    const string h = hex ? hex : "";
    for (size_t i = 0; i + 1 < h.size(); i += 2) out += char(stoi(h.substr(i, 2), nullptr, 16));
    return out;
}

vector<string> split(const string& s, char sep) {
    vector<string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); i++)
        if (i == s.size() || s[i] == sep) { out.push_back(s.substr(start, i - start)); start = i + 1; }
    return out;
}

Ingredient parseIngredient(const string& t) {
    Ingredient g;
    if (t == " " || t.empty()) return g;
    g.empty = false;
    if (t[0] == '#') { g.isTag = true; g.name = t.substr(1); return g; }
    const size_t at = t.find('@');
    g.name = t.substr(0, at);
    if (at != string::npos) {
        if (t.substr(at + 1) == "*") g.anyAux = true;
        else g.aux = atoi(t.c_str() + at + 1);
    }
    return g;
}

struct Book {
    vector<Recipe> list;
    unordered_map<uint32_t, size_t> byId;
    map<string, set<string>> tags;
};

const Book& book() {
    static const Book b = [] {
        Book out;
        for (size_t i = 0; i < kTagRowCount; i++) {
            set<string> items;
            for (const string& n : split(kTagRows[i].items, ';')) if (!n.empty()) items.insert(n);
            out.tags[kTagRows[i].name] = items;
        }
        for (size_t i = 0; i < kRecipeRowCount; i++) {
            const RecipeRow& r = kRecipeRows[i];
            Recipe x;
            x.netId = uint32_t(i + 1);
            x.id = r.id;
            x.shaped = r.kind == 'h';
            x.station = string(r.flags).find('S') != string::npos ? 2 : (r.kind == 'm' ? 3 : 0);
            x.w = r.w; x.h = r.h;
            for (const string& t : split(r.ings, ';')) x.in.push_back(parseIngredient(t));
            x.out = r.out; x.count = r.count; x.aux = r.aux;
            x.nbt = hexToBytes(r.nbtHex);
            x.copyNbt = string(r.flags).find('N') != string::npos || r.kind == 'm';
            x.plainInputs = string(r.flags).find('E') != string::npos;
            if (x.shaped && int(x.in.size()) != x.w * x.h) {
                cout << "[Crafting] recipe " << x.id << " has " << x.in.size() << " cells for " << x.w << "x" << x.h << " -- skipped\n";
                continue;
            }
            out.byId[x.netId] = out.list.size();
            out.list.push_back(std::move(x));
        }
        cout << "[Crafting] " << out.list.size() << " recipes, " << out.tags.size() << " item tags loaded\n";
        return out;
    }();
    return b;
}

int slotCount(const ClientState& s) { return s.craftTableOpen ? 9 : 4; }

void gridCells(ClientState& s, const Slot** cells, int& gw) {
    const int base = s.craftTableOpen ? 4 : 0;
    gw = s.craftTableOpen ? 3 : 2;
    for (int i = 0; i < gw * gw; i++) cells[i] = &s.craftGrid[base + i];
}

void takeFromSlot(ClientState& s, Slot& slot, int n) {
    slot.count = uint16_t(slot.count - n);
    if (slot.count == 0) { clearSlot(slot); slot.stackNetworkId = 0; }
    else slot.stackNetworkId = s.nextStackNetworkId++;
}

// Gives `stack` to the player; what does not fit is dropped at their feet. True if the inventory changed.
bool giveOrDrop(ClientState& s, const Slot& stack) {
    if (stack.count == 0 || stack.name.empty()) return false;
    ResolvedItem item;
    item.name = stack.name; item.aux = stack.aux; item.blockRuntimeId = stack.blockRuntimeId; item.nbt = stack.nbt;
    const int added = addItemToInventory(s, item, stack.count);
    if (added < stack.count) {
        Slot rest = stack;
        rest.count = uint16_t(stack.count - added);
        rest.stackNetworkId = 0;
        throwDroppedItem(s, rest);
    }
    return added > 0;
}

// The result stack of a recipe, with the block id / aux the client needs to draw it.
Slot makeOutput(ClientState& s, const Recipe& r, int times, const string& copiedNbt) {
    Slot out = recipeResult(r, times, copiedNbt);
    out.stackNetworkId = s.nextStackNetworkId++;
    return out;
}


void finishCraft(ClientState& s, const Recipe& r, int times, const string& copiedNbt) {
    s.pendingCreatedOutput = makeOutput(s, r, times, copiedNbt);
    s.craftOutputPending = true;
}

bool timesOk(const Recipe& r, int times) {
    if (times < 1 || times > 64) return false;
    const int total = r.count * times;
    return total >= 1 && total <= int(maxStackSize(r.out));
}

}  // namespace

ClientState::ItemStackSlot recipeResult(const Recipe& r, int times, const string& copiedNbt) {
    typedef ClientState::ItemStackSlot Slot;
    Slot out;
    out.name = r.out;
    out.aux = uint32_t(r.aux);
    // The creative table knows the exact variant (aux) of banners, beds, ... and the block id of block items.
    const CreativeItemDef* exact = nullptr;
    for (size_t i = 0; i < kCreativeItemCount && !exact; i++)
        if (r.out == kCreativeItems[i].name && int(kCreativeItems[i].aux) == r.aux && kCreativeItems[i].nbtLen == 0) exact = &kCreativeItems[i];
    if (exact) {
        out.aux = exact->aux;
        out.blockRuntimeId = exact->blockRuntimeId;
    } else {
        ResolvedItem ri;
        if (resolveItemName(r.out, r.aux, ri)) { out.aux = ri.aux; out.blockRuntimeId = ri.blockRuntimeId; }
        if (r.aux) out.aux = uint32_t(r.aux);
    }
    out.nbt = !r.nbt.empty() ? r.nbt : copiedNbt;
    out.count = uint16_t(r.count * times);
    return out;
}

bool enabled() { return getConfig().crafting; }

const vector<Recipe>& recipes() { return book().list; }

const Recipe* recipeByNetId(uint32_t netId) {
    const Book& b = book();
    auto it = b.byId.find(netId);
    return it == b.byId.end() ? nullptr : &b.list[it->second];
}

bool tagContains(const string& tag, const string& item) {
    const Book& b = book();
    auto it = b.tags.find(tag);
    return it != b.tags.end() && it->second.count(item) > 0;
}

bool ingredientMatches(const Ingredient& ing, const Slot& slot) {
    if (ing.empty) return slot.count == 0;
    if (slot.count == 0 || slot.name.empty()) return false;
    if (ing.isTag) return tagContains(ing.name, slot.name);
    if (slot.name != ing.name) return false;
    return ing.anyAux || int(slot.aux) == ing.aux;
}

namespace {

// Assigns each ingredient a different cell (they can overlap: "any wool" and "white wool").
bool assign(const Recipe& r, const vector<int>& ingIdx, size_t k, const Slot* const* cells, const vector<int>& cellIdx,
            vector<char>& taken, vector<int>& used) {
    if (k == ingIdx.size()) return true;
    for (int c : cellIdx) {
        if (taken[c]) continue;
        if (!ingredientMatches(r.in[ingIdx[k]], *cells[c])) continue;
        if (r.plainInputs && !cells[c]->nbt.empty()) continue;
        taken[c] = 1; used[k] = c;
        if (assign(r, ingIdx, k + 1, cells, cellIdx, taken, used)) return true;
        taken[c] = 0;
    }
    return false;
}

}  // namespace

bool matches(const Recipe& r, const Slot* const* cells, int gw, int gh, vector<int>& used) {
    if (gw < 1 || gh < 1 || gw > 3 || gh > 3) return false;
    vector<int> filled;
    int minX = 9, maxX = -1, minY = 9, maxY = -1;
    for (int y = 0; y < gh; y++)
        for (int x = 0; x < gw; x++)
            if (cells[y * gw + x]->count > 0) {
                filled.push_back(y * gw + x);
                minX = min(minX, x); maxX = max(maxX, x); minY = min(minY, y); maxY = max(maxY, y);
            }
    if (filled.empty()) return false;

    if (!r.shaped) {
        vector<int> ingIdx;
        for (size_t i = 0; i < r.in.size(); i++) if (!r.in[i].empty) ingIdx.push_back(int(i));
        if (ingIdx.size() != filled.size()) return false;
        vector<char> taken(size_t(gw * gh), 0);
        used.assign(ingIdx.size(), -1);
        return assign(r, ingIdx, 0, cells, filled, taken, used);
    }

    if (maxX - minX + 1 != r.w || maxY - minY + 1 != r.h) return false;
    for (int mirror = 0; mirror < 2; mirror++) {
        bool ok = true;
        vector<int> u;
        for (int y = 0; y < r.h && ok; y++)
            for (int x = 0; x < r.w && ok; x++) {
                const Ingredient& ing = r.in[size_t(y * r.w + (mirror ? r.w - 1 - x : x))];
                const int cell = (minY + y) * gw + (minX + x);
                if (!ingredientMatches(ing, *cells[cell])) { ok = false; break; }
                if (!ing.empty) {
                    if (r.plainInputs && !cells[cell]->nbt.empty()) { ok = false; break; }
                    u.push_back(cell);
                }
            }
        if (ok) { used = u; return true; }
    }
    return false;
}

const Recipe* findRecipe(const Slot* const* cells, int gw, int gh, vector<int>& used) {
    for (const Recipe& r : book().list) {
        if (r.station) continue;
        if (r.shaped && (r.w > gw || r.h > gh)) continue;
        if (!r.shaped && int(r.in.size()) > gw * gh) continue;
        if (matches(r, cells, gw, gh, used)) return &r;
    }
    return nullptr;
}

const char* remainderFor(const string& itemName) {
    if (itemName == "minecraft:milk_bucket") return "minecraft:bucket";
    if (itemName == "minecraft:honey_bottle") return "minecraft:glass_bottle";
    return nullptr;
}

int gridIndexForSlot(const ClientState& s, int slot) {
    if (slot >= kSmallBase && slot < kSmallBase + 4) return slot - kSmallBase;
    if (slot >= kLargeBase && slot < kLargeBase + 9 && s.craftTableOpen) return 4 + (slot - kLargeBase);
    return -1;
}

int slotForGridIndex(int index) { return index < 4 ? kSmallBase + index : kLargeBase + (index - 4); }

CraftResult craftFromGrid(ClientState& s, uint32_t recipeNetId, int times) {
    CraftResult res;
    if (!enabled()) return res;
    const Recipe* r = recipeByNetId(recipeNetId);
    if (!r || r->station) { cout << "[Crafting] unknown recipe network id " << recipeNetId << " from " << s.displayName << "\n"; return res; }
    if (s.craftOutputPending && s.pendingCreatedOutput.count > 0) { cout << "[Crafting] " << s.displayName << " crafted again before taking the last result -- refused\n"; return res; }
    if (!timesOk(*r, times)) { cout << "[Crafting] bad craft count " << times << " for " << r->id << "\n"; return res; }

    const Slot* cells[9];
    int gw;
    gridCells(s, cells, gw);
    vector<int> used;
    if (!matches(*r, cells, gw, gw, used)) { cout << "[Crafting] " << s.displayName << "'s grid does not match recipe " << r->id << " -- refused\n"; return res; }
    for (int c : used) if (cells[c]->count < times) { cout << "[Crafting] not enough items for " << times << "x " << r->id << "\n"; return res; }

    const int base = s.craftTableOpen ? 4 : 0;
    string copied;
    if (r->copyNbt) for (int c : used) if (!cells[c]->nbt.empty()) { copied = cells[c]->nbt; break; }
    vector<Slot> leftovers;
    for (int c : used) {
        Slot& slot = s.craftGrid[base + c];
        if (const char* rem = remainderFor(slot.name)) { Slot l; l.name = rem; l.count = uint16_t(times); leftovers.push_back(l); }
        takeFromSlot(s, slot, times);
        res.touchedGrid.push_back(base + c);
    }
    for (Slot& l : leftovers) {
        ResolvedItem ri;
        if (resolveItemName(l.name, 0, ri)) { l.aux = ri.aux; l.blockRuntimeId = ri.blockRuntimeId; }
        if (giveOrDrop(s, l)) res.touchedInventory = true;
    }
    finishCraft(s, *r, times, copied);
    res.ok = true;
    return res;
}

CraftResult craftAuto(ClientState& s, uint32_t recipeNetId, int times) {
    CraftResult res;
    if (!enabled()) return res;
    const Recipe* r = recipeByNetId(recipeNetId);
    if (!r || r->station) { cout << "[Crafting] unknown recipe network id " << recipeNetId << " from " << s.displayName << "\n"; return res; }
    if (s.craftOutputPending && s.pendingCreatedOutput.count > 0) { cout << "[Crafting] auto-craft before taking the last result -- refused\n"; return res; }
    if (!timesOk(*r, times)) return res;
    if (r->shaped ? (r->w > (s.craftTableOpen ? 3 : 2) || r->h > (s.craftTableOpen ? 3 : 2)) : int(r->in.size()) > (s.craftTableOpen ? 9 : 4)) return res;

    // Sources: the active grid first, then the main inventory.
    vector<Slot*> src;
    const int base = s.craftTableOpen ? 4 : 0;
    for (int i = 0; i < slotCount(s); i++) src.push_back(&s.craftGrid[base + i]);
    const size_t gridSources = src.size();
    for (Slot& m : s.mainInventory) src.push_back(&m);
    vector<int> avail(src.size());
    for (size_t i = 0; i < src.size(); i++) avail[i] = src[i]->count;
    vector<int> taken(src.size(), 0);

    string copied;
    for (int t = 0; t < times; t++) {
        for (const Ingredient& ing : r->in) {
            if (ing.empty) continue;
            bool found = false;
            for (size_t i = 0; i < src.size() && !found; i++) {
                if (avail[i] <= 0 || !ingredientMatches(ing, *src[i])) continue;
                if (r->plainInputs && !src[i]->nbt.empty()) continue;
                avail[i]--; taken[i]++; found = true;
                if (r->copyNbt && copied.empty()) copied = src[i]->nbt;
            }
            if (!found) return res;      // not enough: nothing was changed
        }
    }
    vector<Slot> leftovers;
    for (size_t i = 0; i < src.size(); i++) {
        if (!taken[i]) continue;
        if (const char* rem = remainderFor(src[i]->name)) { Slot l; l.name = rem; l.count = uint16_t(taken[i]); leftovers.push_back(l); }
        takeFromSlot(s, *src[i], taken[i]);
        if (i < gridSources) res.touchedGrid.push_back(base + int(i)); else res.touchedInventory = true;
    }
    for (Slot& l : leftovers) {
        ResolvedItem ri;
        if (resolveItemName(l.name, 0, ri)) { l.aux = ri.aux; l.blockRuntimeId = ri.blockRuntimeId; }
        giveOrDrop(s, l);
        res.touchedInventory = true;
    }
    finishCraft(s, *r, times, copied);
    res.ok = true;
    return res;
}

void returnItems(ClientState& s, bool resync) {
    bool changed = false;
    for (Slot& g : s.craftGrid) {
        if (g.count == 0) continue;
        changed |= giveOrDrop(s, g);
        clearSlot(g); g.stackNetworkId = 0;
    }
    if (s.craftOutputPending && s.pendingCreatedOutput.count > 0) {
        changed |= giveOrDrop(s, s.pendingCreatedOutput);
        s.pendingCreatedOutput = Slot();
    }
    for (Slot& g : s.stationSlot) {
        if (g.count == 0) continue;
        changed |= giveOrDrop(s, g);
        clearSlot(g); g.stackNetworkId = 0;
    }
    s.craftStation = 0;
    s.enchantOffers.clear();
    s.enchantSig.clear();
    s.craftOutputPending = false;
    if (s.cursorItem.count > 0) {
        changed |= giveOrDrop(s, s.cursorItem);
        s.cursorItem = Slot();
        changed = true;
    }
    s.craftTableOpen = false;
    if (changed && resync) resyncInventory(s);
}

bool isCraftingTableBlock(const string& n) { return n == "minecraft:crafting_table"; }

void openTable(int sock, sockaddr_in addr, ClientState& s, int32_t x, int32_t y, int32_t z) {
    if (s.craftTableOpen) return;
    returnItems(s, false);          // anything left in the 2x2 grid goes back first
    s.brewWin.open = false;          // a brewing screen the client did not close
    s.craftTableOpen = true;
    s.craftTableX = x; s.craftTableY = y; s.craftTableZ = z;
    vector<uint8_t> p;
    writeVarInt(p, 46);             // ContainerOpen
    writeUByte(p, kTableWindowId);
    writeUByte(p, 1);               // ContainerType: workbench
    writeZigZag32(p, x);
    writeVarInt(p, uint32_t(y));    // BlockPos Y is an unsigned varint
    writeZigZag32(p, z);
    writeZigZag64(p, -1);           // no actor
    queueGamePacket(s, p);
    flushGamePackets(sock, addr, s);
}

bool isStationBlock(uint8_t station, const string& n) {
    if (station == kStationStonecutter) return n == "minecraft:stonecutter_block";
    if (station == kStationSmithing) return n == "minecraft:smithing_table";
    if (station == kStationAnvil) return n == "minecraft:anvil" || n == "minecraft:chipped_anvil" || n == "minecraft:damaged_anvil";
    if (station == kStationEnchant) return n == "minecraft:enchanting_table";
    if (station == kStationGrindstone) return n == "minecraft:grindstone";
    if (station == kStationLoom) return n == "minecraft:loom";
    if (station == kStationCartography) return n == "minecraft:cartography_table";
    return false;
}

uint8_t stationForBlock(const string& n) {
    for (uint8_t st : {kStationStonecutter, kStationSmithing, kStationAnvil, kStationEnchant, kStationGrindstone, kStationLoom, kStationCartography})
        if (isStationBlock(st, n)) return st;
    return 0;
}

bool containerIsInventory(int c) { return c == 6 || c == 12 || c == 13 || c == 28 || c == 29 || c == 34 || c == 59 || c == 60; }

int stationIndexFor(const ClientState& s, int containerId, int slot) {
    if (containerIsInventory(containerId)) return -1;
    if (s.craftStation == kStationStonecutter) return (slot == 3 || containerId == 53) ? 0 : -1;
    if (s.craftStation == kStationSmithing) {
        if (slot == 51) return 0;
        if (slot == 52) return 1;
        if (slot == 53) return 2;
        if (containerId == 3) return 0;
        if (containerId == 4) return 1;
        if (containerId == 61) return 2;
    }
    // Anvil, enchanting table, grindstone, loom: the UI inventory's slot numbers, or the container names the client uses for them.
    auto pick = [&](int c0, int s0, int c1, int s1, int c2 = -2, int s2 = -2) {
        if (containerId == c0 || slot == s0) return 0;
        if (containerId == c1 || slot == s1) return 1;
        if (containerId == c2 || slot == s2) return 2;
        return -1;
    };
    if (s.craftStation == kStationAnvil) return pick(0, 1, 1, 2);
    if (s.craftStation == kStationEnchant) return pick(22, 14, 23, 15);
    if (s.craftStation == kStationGrindstone) return pick(50, 16, 51, 17);
    if (s.craftStation == kStationLoom) return pick(41, 9, 42, 10, 43, 11);
    if (s.craftStation == kStationCartography) return pick(55, 12, 56, 13);
    return -1;
}

void openStation(int sock, sockaddr_in addr, ClientState& s, uint8_t station, int32_t x, int32_t y, int32_t z) {
    if (s.craftStation == station) return;
    returnItems(s, false);
    s.brewWin.open = false;          // a brewing screen the client did not close
    s.craftStation = station;
    s.craftTableX = x; s.craftTableY = y; s.craftTableZ = z;
    // window id and ContainerType (the game's own numbering) of each screen
    uint8_t window = kSmithingWindowId, type = 33;
    switch (station) {
        case kStationStonecutter: window = kStonecutterWindowId; type = 29; break;
        case kStationSmithing: window = kSmithingWindowId; type = 33; break;
        case kStationAnvil: window = kAnvilWindowId; type = 5; break;
        case kStationEnchant: window = kEnchantWindowId; type = 3; break;
        case kStationGrindstone: window = kGrindstoneWindowId; type = 26; break;
        case kStationLoom: window = kLoomWindowId; type = 24; break;
        case kStationCartography: window = kCartographyWindowId; type = 30; break;
        default: break;
    }
    vector<uint8_t> p;
    writeVarInt(p, 46);             // ContainerOpen
    writeUByte(p, window);
    writeUByte(p, type);
    writeZigZag32(p, x);
    writeVarInt(p, uint32_t(y));
    writeZigZag32(p, z);
    writeZigZag64(p, -1);
    queueGamePacket(s, p);
    flushGamePackets(sock, addr, s);
}

CraftResult craftAtStation(ClientState& s, uint32_t recipeNetId, int times) {
    CraftResult res;
    if (!enabled() || !s.craftStation) return res;
    const Recipe* r = recipeByNetId(recipeNetId);
    if (!r || r->station != s.craftStation) { cout << "[Crafting] recipe network id " << recipeNetId << " does not belong to this workstation (" << s.displayName << ")\n"; return res; }
    if (s.craftOutputPending && s.pendingCreatedOutput.count > 0) { cout << "[Crafting] station craft before taking the last result -- refused\n"; return res; }
    if (r->station == kStationStonecutter) {
        if (!timesOk(*r, times)) return res;
        Slot& in = s.stationSlot[0];
        if (r->in.size() != 1 || !ingredientMatches(r->in[0], in) || in.count < times) { cout << "[Crafting] stonecutter input does not match " << r->id << " -- refused\n"; return res; }
        takeFromSlot(s, in, times);
        res.touchedStation.push_back({53, 3});
        finishCraft(s, *r, times, "");
    } else {
        if (times != 1 || r->in.size() != 3) return res;
        Slot& base = s.stationSlot[0]; Slot& add = s.stationSlot[1]; Slot& tpl = s.stationSlot[2];
        if (!ingredientMatches(r->in[0], tpl) || !ingredientMatches(r->in[1], base) || !ingredientMatches(r->in[2], add)) {
            cout << "[Crafting] smithing slots do not match " << r->id << " -- refused\n"; return res;
        }
        const string keep = base.nbt;                       // enchantments, durability, name
        takeFromSlot(s, tpl, 1); takeFromSlot(s, base, 1); takeFromSlot(s, add, 1);
        res.touchedStation = {{61, 53}, {3, 51}, {4, 52}};
        finishCraft(s, *r, 1, keep);
    }
    res.ok = true;
    return res;
}

bool tableStillUsable(ClientState& s) {
    if (!s.craftTableOpen && !s.craftStation) return true;
    const string block = trueBlockAt(s.craftTableX, s.craftTableY, s.craftTableZ);
    const bool isBlock = s.craftStation ? isStationBlock(s.craftStation, block) : isCraftingTableBlock(block);
    if (isBlock && withinReach(s, s.craftTableX, s.craftTableY, s.craftTableZ)) return true;
    cout << "[Crafting] " << s.displayName << "'s workstation is gone or too far away -- closing it\n";
    returnItems(s, true);
    return false;
}

}  // namespace crafting
