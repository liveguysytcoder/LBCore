#include "ItemEntities.h"
#include "WorldEdits.h"
#include "BlockCollision.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/GameMode.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/PlayerInventory.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <iostream>
#include <random>
#include <set>
#include <vector>

using namespace std;

namespace {
using Clock = chrono::steady_clock;
constexpr auto kLifetime = chrono::minutes(5);
constexpr size_t kMaxItems = 2000;          // safety cap: the oldest item goes first
constexpr float kEyeHeight = 1.62f;

struct Item {
    int64_t id = 0;
    int dim = currentDimension();
    ClientState::ItemStackSlot stack;
    float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
    bool onGround = false;
    Clock::time_point born, pickableAt;
    set<int64_t> viewers;                   // entity ids of the players whose client has this item
};
vector<Item> g_items;
int64_t g_nextId = 1000000;                 // falling blocks use 100000+
Clock::time_point g_lastTick = Clock::now();
uint32_t g_tick = 0;
uint64_t g_revision = 0;

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag txt(uint8_t type, const string& v) { Tag t; t.type = type; t.s = v; return t; }
Tag real(float f) { int32_t b; memcpy(&b, &f, 4); return num(5, b); }
int64_t intOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t ? t->i : 0; }
float realOf(const Tag& c, const char* k) { const int32_t b = int32_t(intOf(c, k)); float f; memcpy(&f, &b, 4); return std::isfinite(f) ? f : 0.0f; }
string textOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t ? t->s : string(); }

// Collision uses the shape of the block that is really there (imported map + edits, see BlockCollision.h): items pass
// through flowers, signs and torches, and rest on a slab or a carpet at its real height instead of at the cell top.
bool solid(float x, float y, float z) { return pointInCollision(x, y, z); }

// First collision on the way straight down from y0 to y1, checked cell by cell so a fast-falling item cannot skip over a
// thin floor (a carpet, a single layer of blocks). On a hit `rest` is the height the item comes to rest at.
bool sweepDown(float x, float z, float y0, float y1, float& rest) {
    const int32_t fx = (int32_t)floorf(x), fz = (int32_t)floorf(z);
    for (int32_t c = (int32_t)floorf(y0); c >= (int32_t)floorf(y1); c--) {
        float surface;
        if (collisionSurfaceInCell(fx, c, fz, surface) && y1 < surface && y0 >= surface - 1e-3f) { rest = surface; return true; }
    }
    return false;
}

void send(ClientState& c, const vector<uint8_t>& p) {
    queueGamePacket(c, p);
    flushGamePackets(serverSocket, c.addr, c);
}

void sendToViewers(const Item& it, const vector<uint8_t>& p) {
    forEachClient([&](ClientState& c) { if (c.spawned && it.viewers.count(c.entityId)) send(c, p); });
}

// AddItemActor (15): unique id, runtime id, item, position, velocity, metadata list, from-fishing.
vector<uint8_t> addPacket(const Item& it) {
    vector<uint8_t> p;
    writeVarInt(p, 15);
    writeZigZag64(p, it.id);
    writeVarInt64(p, (uint64_t)it.id);
    writeStackDescriptor(p, it.stack);
    writeFloat(p, it.x); writeFloat(p, it.y); writeFloat(p, it.z);
    writeFloat(p, it.vx); writeFloat(p, it.vy); writeFloat(p, it.vz);
    writeVarInt(p, 0);
    writeBool(p, false);
    return p;
}

vector<uint8_t> removePacket(int64_t id) {
    vector<uint8_t> p;
    writeVarInt(p, 14);                     // RemoveActor
    writeZigZag64(p, id);
    return p;
}

void sendMove(const Item& it) {
    vector<uint8_t> p;
    writeVarInt(p, 18);                     // MoveActorAbsolute
    writeVarInt64(p, (uint64_t)it.id);
    writeUByte(p, it.onGround ? 1 : 0);
    writeFloat(p, it.x); writeFloat(p, it.y); writeFloat(p, it.z);
    writeUByte(p, 0); writeUByte(p, 0); writeUByte(p, 0);
    sendToViewers(it, p);
}

// Show an item to every player who has its chunk loaded (covers joining, rejoining and walking back).
void updateViewers(Item& it) {
    const pair<int32_t, int32_t> chunk{(int32_t)floorf(it.x / 16.0f), (int32_t)floorf(it.z / 16.0f)};
    set<int64_t> now;
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.dimension != it.dim) return;
        const bool had = it.viewers.count(c.entityId) != 0;
        if (c.sentChunks.count(chunk)) {
            if (!had) send(c, addPacket(it));
            now.insert(c.entityId);
        } else if (had) {
            send(c, removePacket(it.id));
        }
    });
    it.viewers.swap(now);                   // players who left are forgotten
}

void physics(Item& it) {
    const float ox = it.x, oy = it.y, oz = it.z;
    if (solid(it.x, it.y, it.z)) {          // a block was placed on top of it: pop up
        for (int i = 0; i < 8 && solid(it.x, it.y, it.z); i++) it.y = surfaceAbovePoint(it.x, it.y, it.z);
        it.vy = 0;
    } else {
        it.vy = (it.vy - 0.04f) * 0.98f;
        if (it.vx != 0 && solid(it.x + it.vx, it.y, it.z)) it.vx = 0;
        it.x += it.vx;
        if (it.vz != 0 && solid(it.x, it.y, it.z + it.vz)) it.vz = 0;
        it.z += it.vz;
        const float ny = it.y + it.vy;
        it.onGround = false;
        float rest = 0;
        if (it.vy < 0 && sweepDown(it.x, it.z, it.y, ny, rest)) {
            it.y = rest;
            it.vy = 0;
            it.onGround = true;
        } else if (it.vy > 0 && solid(it.x, ny + 0.25f, it.z)) {
            it.vy = 0;
        } else {
            it.y = ny;
        }
        const float friction = it.onGround ? 0.6f : 0.98f;
        it.vx *= friction; it.vz *= friction;
        if (fabsf(it.vx) < 0.005f) it.vx = 0;
        if (fabsf(it.vz) < 0.005f) it.vz = 0;
    }
    if (fabsf(it.x - ox) + fabsf(it.y - oy) + fabsf(it.z - oz) > 0.005f) sendMove(it);
}

// Returns true when the item is gone (fully picked up).
bool tryPickup(Item& it, Clock::time_point now) {
    if (now < it.pickableAt) return false;
    ClientState* taker = nullptr;
    int taken = 0;
    forEachClient([&](ClientState& c) {
        if (taker || c.dimension != it.dim || !c.spawned || !c.receivedAuthInput || c.gameMode == gm::Spectator) return;
        const float feet = c.posY - kEyeHeight;
        if (fabsf(c.posX - it.x) > 1.425f || fabsf(c.posZ - it.z) > 1.425f ||
            it.y < feet - 0.75f || it.y > feet + 2.3f) return;
        ResolvedItem r;
        r.name = it.stack.name; r.aux = it.stack.aux; r.blockRuntimeId = it.stack.blockRuntimeId; r.nbt = it.stack.nbt;
        taken = addItemToInventory(c, r, it.stack.count);
        if (taken > 0) taker = &c;          // a full inventory leaves the item for someone else
    });
    if (!taker) return false;

    // TakeItemActor (17): item runtime id, taker runtime id (a player sees itself as id 1).
    forEachClient([&](ClientState& c) {
        if (!c.spawned || !it.viewers.count(c.entityId)) return;
        vector<uint8_t> p;
        writeVarInt(p, 17);
        writeVarInt64(p, (uint64_t)it.id);
        writeVarInt64(p, &c == taker ? 1 : (uint64_t)taker->entityId);
        queueGamePacket(c, p);
        send(c, removePacket(it.id));
    });
    cout << "[Items] " << taker->displayName << " picked up " << taken << " x " << it.stack.name << "\n";
    resyncInventory(*taker);

    it.stack.count = (uint16_t)(it.stack.count - taken);
    g_revision++;
    if (it.stack.count == 0) return true;
    it.viewers.clear();                     // the rest did not fit: show it again as a new entity
    it.id = g_nextId++;
    updateViewers(it);
    return false;
}

// Vanilla joins identical stacks lying next to each other, which keeps the entity count low.
void mergeStacks() {
    for (size_t a = 0; a < g_items.size(); a++) {
        for (size_t b = a + 1; b < g_items.size();) {
            Item& x = g_items[a];
            Item& y = g_items[b];
            DimensionScope scope(x.dim);
            if (x.dim == y.dim && x.onGround && y.onGround && sameItem(x.stack, y.stack) &&
                x.stack.count + y.stack.count <= maxStackSize(x.stack.name) &&
                fabsf(x.x - y.x) < 0.75f && fabsf(x.z - y.z) < 0.75f && fabsf(x.y - y.y) < 0.5f) {
                x.stack.count = (uint16_t)(x.stack.count + y.stack.count);
                x.born = max(x.born, y.born);
                x.pickableAt = max(x.pickableAt, y.pickableAt);
                sendToViewers(y, removePacket(y.id));
                sendToViewers(x, removePacket(x.id));
                x.viewers.clear();
                x.id = g_nextId++;
                updateViewers(x);
                g_items.erase(g_items.begin() + b);
                g_revision++;
            } else {
                b++;
            }
        }
    }
}

float randomRange(float lo, float hi) {
    static mt19937 rng{random_device{}()};
    return uniform_real_distribution<float>(lo, hi)(rng);
}
}  // namespace

void spawnDroppedItem(const ClientState::ItemStackSlot& stack, float x, float y, float z,
                      float vx, float vy, float vz, int pickupDelayMs) {
    if (stack.count == 0 || stack.name.empty()) return;
    if (g_items.size() >= kMaxItems) {
        sendToViewers(g_items.front(), removePacket(g_items.front().id));
        g_items.erase(g_items.begin());
    }
    Item it;
    it.id = g_nextId++;
    it.stack = stack;
    it.stack.stackNetworkId = 0;
    it.x = x; it.y = y; it.z = z; it.vx = vx; it.vy = vy; it.vz = vz;
    it.born = Clock::now();
    it.pickableAt = it.born + chrono::milliseconds(pickupDelayMs);
    updateViewers(it);
    g_items.push_back(it);
    g_revision++;
}

void spawnBlockDrop(const ClientState::ItemStackSlot& stack, int32_t bx, int32_t by, int32_t bz) {
    spawnDroppedItem(stack, bx + 0.5f, by + 0.25f, bz + 0.5f,
                     randomRange(-0.05f, 0.05f), 0.2f, randomRange(-0.05f, 0.05f), 500);
}

void throwDroppedItem(const ClientState& from, const ClientState::ItemStackSlot& stack) {
    const float yaw = from.yaw * 3.14159265f / 180.0f, pitch = from.pitch * 3.14159265f / 180.0f;
    spawnDroppedItem(stack, from.posX, from.posY - 0.3f, from.posZ,
                     -sinf(yaw) * cosf(pitch) * 0.3f, -sinf(pitch) * 0.3f + 0.1f, cosf(yaw) * cosf(pitch) * 0.3f, 2000);
}

void tickItemEntities() {
    const auto now = Clock::now();
    if (g_items.empty()) { g_lastTick = now; return; }
    const chrono::milliseconds step(50);
    int steps = 0;
    while (now - g_lastTick >= step && steps < 4) {
        g_lastTick += step;
        steps++;
        g_tick++;
        for (size_t i = 0; i < g_items.size();) {
            Item& it = g_items[i];
            DimensionScope scope(it.dim);
            if (now - it.born >= kLifetime || it.y < float(dimensionMinY() - 64)) {
                sendToViewers(it, removePacket(it.id));
                g_items.erase(g_items.begin() + i);
                g_revision++;
                continue;
            }
            // Resting items only need an occasional check (the block under them may be gone).
            if (!it.onGround || g_tick % 5 == 0) physics(it);
            if (g_tick % 5 == 0) updateViewers(it);
            if (g_tick % 2 == 0 && tryPickup(it, now)) { g_items.erase(g_items.begin() + i); continue; }
            i++;
        }
        if (g_tick % 20 == 0) mergeStacks();
    }
    if (steps == 4) g_lastTick = now;
}

bool itemEntitiesMoving() {
    for (const Item& it : g_items) if (!it.onGround) return true;
    return false;
}

uint64_t droppedItemsRevision() { return g_revision; }

Tag saveDroppedItems() {
    Tag list;
    list.type = 9;
    list.elemType = 10;
    const auto now = Clock::now();
    for (const Item& it : g_items) {
        Tag t;
        t.type = 10;
        t.fields["Name"] = txt(8, it.stack.name);
        t.fields["Count"] = num(2, it.stack.count);
        t.fields["Aux"] = num(3, it.stack.aux);
        t.fields["Block"] = num(3, it.stack.blockRuntimeId);
        t.fields["Nbt"] = txt(7, it.stack.nbt);
        t.fields["x"] = real(it.x); t.fields["y"] = real(it.y); t.fields["z"] = real(it.z);
        t.fields["Dim"] = num(3, it.dim);
        t.fields["AgeMs"] = num(4, chrono::duration_cast<chrono::milliseconds>(now - it.born).count());
        list.list.push_back(std::move(t));
    }
    return list;
}

void loadDroppedItems(const Tag& list) {
    for (const Tag& t : list.list) {
        ClientState::ItemStackSlot s;
        s.name = textOf(t, "Name");
        s.count = uint16_t(intOf(t, "Count"));
        s.aux = uint32_t(intOf(t, "Aux"));
        s.blockRuntimeId = int32_t(intOf(t, "Block"));
        s.nbt = textOf(t, "Nbt");
        if (s.name.empty() || s.count == 0) { cout << "[Items] a damaged saved item was skipped\n"; continue; }
        const size_t before = g_items.size();
        DimensionScope scope(int(intOf(t, "Dim")));
        spawnDroppedItem(s, realOf(t, "x"), realOf(t, "y"), realOf(t, "z"), 0, 0, 0, 500);
        if (g_items.size() > before)
            g_items.back().born -= chrono::milliseconds(max<int64_t>(0, min<int64_t>(intOf(t, "AgeMs"), 300000)));
    }
}

void forgetItemViewer(int64_t playerEntityId) {
    for (Item& it : g_items) it.viewers.erase(playerEntityId);
}
