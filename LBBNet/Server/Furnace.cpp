#include "Furnace.h"
#include "FurnaceUI.h"
#include "../Packets/BlockHash.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../World/BlockEntities.h"
#include "../World/Dimension.h"
#include "../World/ImportedWorld.h"
#include "../World/ItemEntities.h"
#include "../World/WorldEdits.h"
#include "../World/WorldState.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <tuple>

using namespace std;

namespace furnace {

namespace {

struct Entry {
    int dim = 0;
    int32_t x = 0, y = 0, z = 0;
    State st;
    bool dirty = false;
};
using Key = tuple<int, int32_t, int32_t, int32_t>;
map<Key, Entry> g_furnaces;                 // adopted furnaces; node addresses stay valid while the entry exists
int32_t g_nextStackId = 1 << 28;            // ids for stacks the furnace itself changes; apart from the players' counters

void logOnce(const string& what) {
    static set<string> done;
    if (done.size() < 50 && done.insert(what).second) cout << "[Furnace] " << what << "\n";
}

int32_t newStackId() { return g_nextStackId++; }

// ------------------------------------------------------------------ blocks
struct BlockInfo { const char* name; smelting::Kind kind; bool lit; };
constexpr BlockInfo kBlocks[] = {
    {"minecraft:furnace", smelting::Kind::Furnace, false},      {"minecraft:lit_furnace", smelting::Kind::Furnace, true},
    {"minecraft:blast_furnace", smelting::Kind::Blast, false},  {"minecraft:lit_blast_furnace", smelting::Kind::Blast, true},
    {"minecraft:smoker", smelting::Kind::Smoker, false},        {"minecraft:lit_smoker", smelting::Kind::Smoker, true},
};

// ------------------------------------------------------------------ saved form
Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag str(const string& s) { Tag t; t.type = 8; t.s = s; return t; }
int64_t intOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t && t->type >= 1 && t->type <= 4 ? t->i : 0; }
string stringOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t && t->type == 8 ? t->s : string(); }

Tag toTag(const Entry& e) {
    Tag t;
    t.type = 10;
    t.fields["id"] = str(entityIdFor(e.st.kind));
    t.fields["x"] = num(3, e.x); t.fields["y"] = num(3, e.y); t.fields["z"] = num(3, e.z);
    t.fields["isMovable"] = num(1, 1);
    t.fields["CookTime"] = num(2, e.st.cookTime);
    t.fields["BurnTime"] = num(2, e.st.burnTime);
    t.fields["BurnDuration"] = num(2, e.st.burnDuration);
    t.fields["StoredXPInt"] = num(3, int64_t(e.st.xp));
    int32_t xpBits;
    memcpy(&xpBits, &e.st.xp, 4);
    t.fields["LBXp"] = num(5, xpBits);
    Tag items;
    items.type = 9;
    items.elemType = 10;
    for (int i = 0; i < 3; i++) {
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
bool fromTag(const Tag& t, State& out) {
    State f = out;
    f.cookTime = int(intOf(t, "CookTime"));
    f.burnTime = int(intOf(t, "BurnTime"));
    f.burnDuration = int(intOf(t, "BurnDuration"));
    if (const Tag* xp = t.get("LBXp")) { const int32_t b = int32_t(xp->i); memcpy(&f.xp, &b, 4); if (!isfinite(f.xp) || f.xp < 0) f.xp = 0; }
    else f.xp = float(intOf(t, "StoredXPInt"));
    if (f.cookTime < 0 || f.cookTime > 400) f.cookTime = 0;
    if (f.burnTime < 0 || f.burnTime > 30000) f.burnTime = 0;
    if (f.burnDuration < f.burnTime || f.burnDuration > 30000) f.burnDuration = f.burnTime;
    for (Slot& s : f.slot) s = Slot();

    if (const Tag* own = t.get("LBItems"); own && own->type == 9) {
        for (const Tag& it : own->list) {
            const int slot = int(intOf(it, "Slot"));
            const int64_t count = intOf(it, "Count");
            const string name = stringOf(it, "Name");
            if (slot < 0 || slot > 2 || count <= 0 || count > 255 || name.empty()) { logOnce("a damaged saved furnace item was skipped"); continue; }
            Slot& s = f.slot[slot];
            s.name = name; s.count = uint16_t(count); s.aux = uint32_t(intOf(it, "Aux")); s.blockRuntimeId = int32_t(intOf(it, "BlockRuntimeId"));
            if (const Tag* u = it.get("UserData"); u && u->type == 7) s.nbt = u->s;
            s.stackNetworkId = newStackId();
        }
    } else {
        for (const ChestItem& ci : itemsFrom(t, 3)) {
            Slot& s = f.slot[ci.slot];
            s.name = ci.name; s.count = ci.count; s.aux = ci.aux; s.blockRuntimeId = ci.blockRuntimeId; s.nbt = ci.nbt;
            s.stackNetworkId = newStackId();
        }
    }
    f.cookTotal = smelting::cookTicks(f.kind);
    out = f;
    return true;
}

smelting::Kind kindOfEntityId(const string& id, bool& known) {
    known = true;
    if (id == "Furnace") return smelting::Kind::Furnace;
    if (id == "BlastFurnace") return smelting::Kind::Blast;
    if (id == "Smoker") return smelting::Kind::Smoker;
    known = false;
    return smelting::Kind::Furnace;
}

// ------------------------------------------------------------------ the fire and the lit block
bool sameStack(const Slot& a, const Slot& b) { return a.name == b.name && a.aux == b.aux && a.nbt == b.nbt; }

bool makeResult(const smelting::Recipe& r, Slot& out) {
    ResolvedItem ri;
    if (!resolveItemName(r.out, 0, ri)) { logOnce("no item " + r.out + "; nothing is cooked into it"); return false; }
    out = Slot();
    out.name = ri.name; out.aux = ri.aux; out.blockRuntimeId = ri.blockRuntimeId; out.nbt = ri.nbt; out.count = 1;
    return true;
}

bool canBurn(const State& f, const smelting::Recipe* r) {
    const Slot& in = f.slot[kIngredient];
    if (!r || in.count == 0) return false;
    Slot result;
    if (!makeResult(*r, result)) return false;
    const Slot& out = f.slot[kOutput];
    if (out.count == 0) return true;
    return sameStack(out, result) && out.count + 1 <= maxStackSize(out.name);
}

// Turns the block at the furnace's position into its lit / unlit variant, keeping the way it faces.
void setLitBlock(const Entry& e, bool lit) {
    DimensionScope scope(e.dim);
    const string current = trueBlockAt(e.x, e.y, e.z);
    smelting::Kind kind;
    bool isLit;
    if (!isFurnaceBlock(current, &kind, &isLit) || isLit == lit) return;
    const char* target = blockNameFor(kind, lit);
    const int32_t hash = trueBlockHashAt(e.x, e.y, e.z);
    for (const char* dir : {"south", "west", "north", "east"}) {
        const vector<pair<string, BlockStateValue>> st = {{"minecraft:cardinal_direction", BlockStateValue::ofString(dir)}};
        if (computeBlockHash(current, st) != hash) continue;
        const int32_t newHash = computeBlockHash(target, st);
        {
            KeepBlockEntity keep;
            recordBlockEdit(e.x, e.y, e.z, target, newHash);
        }
        broadcastUpdateBlock(e.x, e.y, e.z, newHash);
        return;
    }
    logOnce("a furnace faces a direction this server does not know; it stays " + current);
}

// ------------------------------------------------------------------ adoption
Entry* adopt(int dim, int32_t x, int32_t y, int32_t z, const string& blockName) {
    smelting::Kind kind;
    bool lit;
    if (!isFurnaceBlock(blockName, &kind, &lit)) return nullptr;
    Entry e;
    e.dim = dim; e.x = x; e.y = y; e.z = z;
    e.st.kind = kind;
    e.st.cookTotal = smelting::cookTicks(kind);

    DimensionScope scope(dim);
    string edited;
    if (const Tag* saved = blockDataAt(dim, x, y, z)) {
        fromTag(*saved, e.st);
    } else if (!blockEditAt(x, y, z, edited)) {          // an untouched block of the map: its own entity
        Tag mapEntity;
        if (importedBlockEntity(x, y, z, mapEntity)) {
            bool known;
            kindOfEntityId(stringOf(mapEntity, "id"), known);
            if (known) fromTag(mapEntity, e.st);
        }
    }
    e.dirty = true;                                      // first adoption: write it, so the map's entity is replaced
    auto it = g_furnaces.emplace(Key{dim, x, y, z}, std::move(e)).first;
    return &it->second;
}

Entry* entryAt(int dim, int32_t x, int32_t y, int32_t z) {
    auto it = g_furnaces.find(Key{dim, x, y, z});
    return it == g_furnaces.end() ? nullptr : &it->second;
}

void dropContents(const Entry& e) {
    DimensionScope scope(e.dim);
    for (const Slot& s : e.st.slot) {
        if (s.count == 0 || s.name.empty()) continue;
        const float a = float(rand() % 628) / 100.0f, v = 0.05f + float(rand() % 8) / 100.0f;
        Slot drop = s;
        drop.stackNetworkId = 0;
        spawnDroppedItem(drop, float(e.x) + 0.5f, float(e.y) + 0.5f, float(e.z) + 0.5f, cosf(a) * v, 0.15f, sinf(a) * v, 500);
    }
}

void onBlockChange(int dim, int32_t x, int32_t y, int32_t z, const string& oldName, const string& newName) {
    smelting::Kind oldKind, newKind;
    if (!isFurnaceBlock(oldName, &oldKind)) return;
    if (isFurnaceBlock(newName, &newKind) && newKind == oldKind) return;      // the same furnace in another state
    Entry* e = entryAt(dim, x, y, z);
    Entry fresh;
    if (!e) {                                    // never opened: the map's (or the saved) contents still belong to the block
        e = adopt(dim, x, y, z, oldName);
        if (!e) return;
    }
    fresh = *e;
    g_furnaces.erase(Key{dim, x, y, z});         // out of the registry first: it can only be dropped once
    closeViewersAt(dim, x, y, z);
    dropContents(fresh);
    cout << "[Furnace] broken at (" << x << ", " << y << ", " << z << "): contents dropped\n";
}

}  // namespace

// ============================================================ public
bool isFurnaceBlock(const string& n, smelting::Kind* kind, bool* lit) {
    for (const BlockInfo& b : kBlocks)
        if (n == b.name) { if (kind) *kind = b.kind; if (lit) *lit = b.lit; return true; }
    return false;
}

const char* blockNameFor(smelting::Kind kind, bool lit) {
    for (const BlockInfo& b : kBlocks) if (b.kind == kind && b.lit == lit) return b.name;
    return "minecraft:furnace";
}

const char* entityIdFor(smelting::Kind kind) {
    return kind == smelting::Kind::Furnace ? "Furnace" : kind == smelting::Kind::Blast ? "BlastFurnace" : "Smoker";
}

bool mayPlace(int slotIndex, const Slot& item) {
    if (slotIndex == kOutput) return false;
    if (slotIndex == kFuel) return smelting::fuelTicks(item.name) > 0;
    return true;
}

bool tickState(State& f) {
    Slot& in = f.slot[kIngredient];
    Slot& fuel = f.slot[kFuel];
    Slot& out = f.slot[kOutput];
    const bool wasLit = f.burnTime > 0;
    if (wasLit) f.burnTime--;
    const bool hasInput = in.count > 0, hasFuel = fuel.count > 0;
    f.cookTotal = smelting::cookTicks(f.kind);

    if (f.burnTime > 0 || (hasFuel && hasInput)) {
        const smelting::Recipe* r = hasInput ? smelting::find(in.name, f.kind) : nullptr;
        if (f.burnTime <= 0 && canBurn(f, r) && hasFuel) {
            const int ticks = smelting::fuelTicks(fuel.name);
            if (ticks > 0) {
                f.burnTime = ticks;
                f.burnDuration = ticks;
                if (const char* leftover = smelting::fuelRemainder(fuel.name)) {
                    ResolvedItem ri;
                    fuel = Slot();
                    if (resolveItemName(leftover, 0, ri)) { fuel.name = ri.name; fuel.aux = ri.aux; fuel.blockRuntimeId = ri.blockRuntimeId; fuel.nbt = ri.nbt; fuel.count = 1; }
                } else {
                    fuel.count--;
                    if (fuel.count == 0) fuel = Slot();
                }
                fuel.stackNetworkId = fuel.count ? newStackId() : 0;
            }
        }
        if (f.burnTime > 0 && canBurn(f, r)) {
            if (++f.cookTime >= f.cookTotal) {
                f.cookTime = 0;
                Slot result;
                if (makeResult(*r, result)) {
                    if (out.count == 0) { out = result; }
                    else out.count++;
                    out.stackNetworkId = newStackId();
                    in.count--;
                    if (in.count == 0) in = Slot();
                    in.stackNetworkId = in.count ? newStackId() : 0;
                    f.xp += r->xp;
                }
            }
        } else {
            f.cookTime = 0;
        }
    } else if (f.cookTime > 0) {
        f.cookTime = max(0, f.cookTime - 2);         // the progress fades while the fire is out
    }
    return wasLit != (f.burnTime > 0);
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
    for (auto& kv : g_furnaces) {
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

size_t count() { return g_furnaces.size(); }
void forgetAll() { g_furnaces.clear(); }

void tickOnce() {
    static int sinceSave = 0;
    for (auto it = g_furnaces.begin(); it != g_furnaces.end();) {
        Entry& e = it->second;
        DimensionScope scope(e.dim);
        const string block = trueBlockAt(e.x, e.y, e.z);
        smelting::Kind kind;
        if (!isFurnaceBlock(block, &kind) || kind != e.st.kind) {
            // Not a furnace any more and nobody told us (a block change that bypassed the hook): do not lose the items.
            logOnce("a furnace block disappeared without a notice; its contents are dropped");
            const Entry gone = e;
            it = g_furnaces.erase(it);
            closeViewersAt(gone.dim, gone.x, gone.y, gone.z);
            dropContents(gone);
            removeBlockData(gone.dim, gone.x, gone.y, gone.z);
            continue;
        }
        const Slot before[3] = {e.st.slot[0], e.st.slot[1], e.st.slot[2]};
        const int cook = e.st.cookTime, burn = e.st.burnTime, dur = e.st.burnDuration;
        tickState(e.st);
        unsigned changedSlots = 0;
        for (int i = 0; i < 3; i++)
            if (before[i].count != e.st.slot[i].count || before[i].name != e.st.slot[i].name || before[i].stackNetworkId != e.st.slot[i].stackNetworkId)
                changedSlots |= 1u << i;
        const bool progress = cook != e.st.cookTime || burn != e.st.burnTime || dur != e.st.burnDuration;
        if (changedSlots || progress) e.dirty = true;
        bool blockLit = false;
        isFurnaceBlock(block, nullptr, &blockLit);
        if (blockLit != (e.st.burnTime > 0)) setLitBlock(e, e.st.burnTime > 0);     // also fixes a map furnace saved half way
        if (changedSlots || progress) syncViewers(e.dim, e.x, e.y, e.z, e.st, changedSlots, progress);
        ++it;
    }
    tickViewers();
    if (++sinceSave >= 100) { sinceSave = 0; saveAll(); }       // every five seconds
}

void tick() { tickOnce(); }     // ONE game tick (the tick system calls this 20 times a second)

}  // namespace furnace
