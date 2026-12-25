#include "Brewing.h"
#include "BrewingUI.h"
#include "Potions.h"
#include "../Packets/BlockHash.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../World/BlockEntities.h"
#include "../World/Dimension.h"
#include "../World/ImportedWorld.h"
#include "../World/ItemEntities.h"
#include "../World/WorldEdits.h"
#include "../World/WorldState.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <tuple>

using namespace std;

namespace brewing {

namespace {

const char* const kBlock = "minecraft:brewing_stand";

struct Entry {
    int dim = 0;
    int32_t x = 0, y = 0, z = 0;
    State st;
    bool dirty = false;
};
using Key = tuple<int, int32_t, int32_t, int32_t>;
map<Key, Entry> g_stands;               // node addresses stay valid while the entry exists
int32_t g_nextStackId = 1 << 29;        // apart from the players' and the furnaces' counters

int32_t newStackId() { return g_nextStackId++; }

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag str(const string& s) { Tag t; t.type = 8; t.s = s; return t; }
int64_t intOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t && t->type >= 1 && t->type <= 4 ? t->i : 0; }
string stringOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t && t->type == 8 ? t->s : string(); }

Tag toTag(const Entry& e) {
    Tag t;
    t.type = 10;
    t.fields["id"] = str("BrewingStand");
    t.fields["x"] = num(3, e.x); t.fields["y"] = num(3, e.y); t.fields["z"] = num(3, e.z);
    t.fields["isMovable"] = num(1, 1);
    t.fields["CookTime"] = num(2, e.st.brewTime);
    t.fields["FuelAmount"] = num(2, e.st.fuel);
    t.fields["FuelTotal"] = num(2, e.st.fuelTotal);
    t.fields["LBBrewing"] = str(e.st.brewing);
    Tag items;
    items.type = 9;
    items.elemType = 10;
    for (int i = 0; i < kSlots; i++) {
        const Slot& s = e.st.slot[i];
        if (s.count == 0 || s.name.empty()) continue;
        Tag it;
        it.type = 10;
        it.fields["Slot"] = num(1, i);
        it.fields["Name"] = str(s.name);
        it.fields["Count"] = num(2, s.count);
        it.fields["Aux"] = num(3, s.aux);
        it.fields["BlockRuntimeId"] = num(3, s.blockRuntimeId);
        Tag nbt; nbt.type = 7; nbt.s = s.nbt;
        it.fields["UserData"] = nbt;
        items.list.push_back(std::move(it));
    }
    t.fields["LBItems"] = std::move(items);
    return t;
}

// From our own saved form or from a map's block entity.
void fromTag(const Tag& t, State& out) {
    State f;
    f.brewTime = int(intOf(t, "CookTime"));
    f.fuel = int(intOf(t, "FuelAmount"));
    f.fuelTotal = int(intOf(t, "FuelTotal"));
    if (f.brewTime < 0 || f.brewTime > kBrewTicks) f.brewTime = 0;
    if (f.fuel < 0 || f.fuel > kFuelCharges) f.fuel = 0;
    if (f.fuelTotal < f.fuel || f.fuelTotal > kFuelCharges) f.fuelTotal = f.fuel ? kFuelCharges : 0;

    if (const Tag* own = t.get("LBItems"); own && own->type == 9) {
        for (const Tag& it : own->list) {
            const int slot = int(intOf(it, "Slot"));
            const int64_t count = intOf(it, "Count");
            const string name = stringOf(it, "Name");
            if (slot < 0 || slot >= kSlots || count <= 0 || count > 255 || name.empty()) { cout << "[Brewing] a damaged saved item was skipped\n"; continue; }
            Slot& s = f.slot[slot];
            s.name = name; s.count = uint16_t(count); s.aux = uint32_t(intOf(it, "Aux")); s.blockRuntimeId = int32_t(intOf(it, "BlockRuntimeId"));
            if (const Tag* u = it.get("UserData"); u && u->type == 7) s.nbt = u->s;
            s.stackNetworkId = newStackId();
        }
    } else {
        for (const ChestItem& ci : itemsFrom(t, kSlots)) {
            Slot& s = f.slot[ci.slot];
            s.name = ci.name; s.count = ci.count; s.aux = ci.aux; s.blockRuntimeId = ci.blockRuntimeId; s.nbt = ci.nbt;
            s.stackNetworkId = newStackId();
        }
    }
    f.brewing = stringOf(t, "LBBrewing");
    if (f.brewTime > 0 && f.brewing.empty()) f.brewing = f.slot[kIngredient].name;      // a map stand saved mid-brew
    out = f;
}

bool canBrew(const State& s) {
    const Slot& in = s.slot[kIngredient];
    if (in.count == 0) return false;
    string name;
    uint32_t aux;
    for (int i = kFirstBottle; i <= kLastBottle; i++)
        if (s.slot[i].count && potions::brew(in.name, s.slot[i].name, s.slot[i].aux, name, aux)) return true;
    return false;
}

void finishBrew(State& s) {
    Slot& in = s.slot[kIngredient];
    for (int i = kFirstBottle; i <= kLastBottle; i++) {
        Slot& b = s.slot[i];
        string name;
        uint32_t aux;
        if (!b.count || !potions::brew(in.name, b.name, b.aux, name, aux)) continue;
        b.name = name; b.aux = aux; b.blockRuntimeId = 0;
        b.stackNetworkId = newStackId();
    }
    const bool breath = in.name == "minecraft:dragon_breath";      // leaves its bottle behind
    if (--in.count == 0) in = Slot();
    else in.stackNetworkId = newStackId();
    if (breath) {
        if (in.count == 0) { in.name = "minecraft:glass_bottle"; in.count = 1; in.stackNetworkId = newStackId(); }
        else s.spilledBottles++;
    }
}

Entry* entryAt(int dim, int32_t x, int32_t y, int32_t z) {
    auto it = g_stands.find(Key{dim, x, y, z});
    return it == g_stands.end() ? nullptr : &it->second;
}

Entry* adopt(int dim, int32_t x, int32_t y, int32_t z, const string& blockName) {
    if (!isStandBlock(blockName)) return nullptr;
    Entry e;
    e.dim = dim; e.x = x; e.y = y; e.z = z;
    DimensionScope scope(dim);
    string edited;
    if (const Tag* saved = blockDataAt(dim, x, y, z)) {
        fromTag(*saved, e.st);
    } else if (!blockEditAt(x, y, z, edited)) {          // an untouched block of the map: its own entity
        Tag mapEntity;
        if (importedBlockEntity(x, y, z, mapEntity) && stringOf(mapEntity, "id") == "BrewingStand") fromTag(mapEntity, e.st);
    }
    e.dirty = true;
    auto it = g_stands.emplace(Key{dim, x, y, z}, std::move(e)).first;
    return &it->second;
}

void drop(const Entry& e, Slot s) {
    const float a = float(rand() % 628) / 100.0f, v = 0.05f + float(rand() % 8) / 100.0f;
    s.stackNetworkId = 0;
    spawnDroppedItem(s, float(e.x) + 0.5f, float(e.y) + 0.5f, float(e.z) + 0.5f, cosf(a) * v, 0.15f, sinf(a) * v, 500);
}

void dropContents(const Entry& e) {
    DimensionScope scope(e.dim);
    for (const Slot& s : e.st.slot)
        if (s.count && !s.name.empty()) drop(e, s);
}

void refreshBlock(const Entry& e) {          // the bottles on the block model; the caller set the dimension
    const int32_t want = blockHash(e.st.slot[1].count > 0, e.st.slot[2].count > 0, e.st.slot[3].count > 0);
    if (trueBlockHashAt(e.x, e.y, e.z) == want) return;
    {
        KeepBlockEntity keep;
        recordBlockEdit(e.x, e.y, e.z, kBlock, want);
    }
    broadcastUpdateBlock(e.x, e.y, e.z, want);
}

void onBlockChange(int dim, int32_t x, int32_t y, int32_t z, const string& oldName, const string& newName) {
    if (!isStandBlock(oldName) || isStandBlock(newName)) return;
    Entry* e = entryAt(dim, x, y, z);
    if (!e) e = adopt(dim, x, y, z, oldName);      // never opened: the map's / saved contents still belong to the block
    if (!e) return;
    const Entry gone = *e;
    g_stands.erase(Key{dim, x, y, z});             // out of the registry first: it can only be dropped once
    closeViewersAt(dim, x, y, z);
    dropContents(gone);
    cout << "[Brewing] broken at (" << x << ", " << y << ", " << z << "): contents dropped\n";
}

}  // namespace

bool isStandBlock(const string& n) { return n == kBlock; }

int32_t blockHash(bool a, bool b, bool c) {
    return computeBlockHash(kBlock, {{"brewing_stand_slot_a_bit", BlockStateValue::ofByte(a)},
                                     {"brewing_stand_slot_b_bit", BlockStateValue::ofByte(b)},
                                     {"brewing_stand_slot_c_bit", BlockStateValue::ofByte(c)}});
}

bool mayPlace(int slotIndex, const Slot& item) {
    if (slotIndex == kIngredient) return potions::isIngredient(item.name);
    if (slotIndex == kFuel) return item.name == "minecraft:blaze_powder";
    if (slotIndex >= kFirstBottle && slotIndex <= kLastBottle) return potions::isBottle(item.name) || item.name == "minecraft:glass_bottle";
    return false;
}

int maxCount(int slotIndex) { return slotIndex >= kFirstBottle && slotIndex <= kLastBottle ? 1 : 64; }

void tickState(State& s) {
    Slot& fuel = s.slot[kFuel];
    if (s.fuel <= 0 && fuel.count && fuel.name == "minecraft:blaze_powder") {
        s.fuel = s.fuelTotal = kFuelCharges;
        if (--fuel.count == 0) fuel = Slot();
        else fuel.stackNetworkId = newStackId();
    }
    const bool possible = canBrew(s);
    if (s.brewTime > 0) {
        if (!possible || s.slot[kIngredient].name != s.brewing) s.brewTime = 0;     // the charge is lost, as in vanilla
        else if (--s.brewTime == 0) finishBrew(s);
    } else if (possible && s.fuel > 0) {
        s.fuel--;
        s.brewTime = kBrewTicks;
        s.brewing = s.slot[kIngredient].name;
    }
}

State* existing(int dim, int32_t x, int32_t y, int32_t z) {
    Entry* e = entryAt(dim, x, y, z);
    return e ? &e->st : nullptr;
}

State* stateAt(int dim, int32_t x, int32_t y, int32_t z) {
    if (Entry* e = entryAt(dim, x, y, z)) return &e->st;
    DimensionScope scope(dim);
    Entry* e = adopt(dim, x, y, z, trueBlockAt(x, y, z));
    return e ? &e->st : nullptr;
}

void touch(int dim, int32_t x, int32_t y, int32_t z) {
    if (Entry* e = entryAt(dim, x, y, z)) e->dirty = true;
}

void saveAll() {
    bool any = false;
    for (auto& kv : g_stands) {
        Entry& e = kv.second;
        if (!e.dirty) continue;
        setBlockDataDeferred(e.dim, toTag(e));
        e.dirty = false;
        any = true;
    }
    if (any) flushBlockData();
}

void installHooks() {
    static bool done = false;
    if (!done) { done = true; addBlockChangeHook(onBlockChange); }
}

size_t count() { return g_stands.size(); }
void forgetAll() { g_stands.clear(); }

void tick() {
    static int sinceSave = 0;
    for (auto it = g_stands.begin(); it != g_stands.end();) {
        Entry& e = it->second;
        DimensionScope scope(e.dim);
        if (!isStandBlock(trueBlockAt(e.x, e.y, e.z))) {       // changed without a notice: do not lose the items
            const Entry gone = e;
            it = g_stands.erase(it);
            cout << "[Brewing] a stand disappeared without a notice; its contents are dropped\n";
            closeViewersAt(gone.dim, gone.x, gone.y, gone.z);
            dropContents(gone);
            removeBlockData(gone.dim, gone.x, gone.y, gone.z);
            continue;
        }
        Slot before[kSlots];
        for (int i = 0; i < kSlots; i++) before[i] = e.st.slot[i];
        const int brew = e.st.brewTime, fuel = e.st.fuel, total = e.st.fuelTotal;
        tickState(e.st);
        for (; e.st.spilledBottles > 0; e.st.spilledBottles--) {
            Slot b;
            b.name = "minecraft:glass_bottle"; b.count = 1;
            drop(e, b);
        }
        unsigned changed = 0;
        for (int i = 0; i < kSlots; i++)
            if (before[i].count != e.st.slot[i].count || before[i].name != e.st.slot[i].name || before[i].stackNetworkId != e.st.slot[i].stackNetworkId)
                changed |= 1u << i;
        const bool progress = brew != e.st.brewTime || fuel != e.st.fuel || total != e.st.fuelTotal;
        if (changed || progress) e.dirty = true;
        refreshBlock(e);
        if (changed || progress) syncViewers(e.dim, e.x, e.y, e.z, e.st, changed, progress);
        ++it;
    }
    tickViewers();
    if (++sinceSave >= 100) { sinceSave = 0; saveAll(); }
}

}  // namespace brewing
