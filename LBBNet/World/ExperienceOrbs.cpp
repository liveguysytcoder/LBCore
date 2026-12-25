#include "../Server/ItemRules.h"
#include "../Server/ToolRules.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/InventoryContentPacket.h"
#include <algorithm>
#include <vector>
#include <cstdlib>
#include "ExperienceOrbs.h"
#include "BlockCollision.h"
#include "WorldEdits.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/GameMode.h"
#include "../Server/Experience.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>
#include <set>
#include <vector>

using namespace std;

namespace orbs {
namespace {
using Clock = chrono::steady_clock;
constexpr int kLifetimeTicks = 6000;       // 5 minutes
constexpr size_t kMaxOrbs = 600;           // safety cap: beyond it new XP joins the nearest orb
constexpr float kEye = 1.62f;

struct Orb {
    int64_t id = 0;
    int dim = 0;
    int value = 1;
    float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
    bool onGround = false;
    int age = 0;
    set<int64_t> viewers;
};
vector<Orb> g_orbs;
int64_t g_nextId = 3000000;
uint64_t g_revision = 0;
bool g_moving = false;

mt19937& rng() { static mt19937 r{random_device{}()}; return r; }
float frand(float lo, float hi) { return uniform_real_distribution<float>(lo, hi)(rng()); }

void send(ClientState& c, const vector<uint8_t>& p) {
    queueGamePacket(c, p);
    flushGamePackets(serverSocket, c.addr, c);
}
void toViewers(const Orb& o, const vector<uint8_t>& p) {
    forEachClient([&](ClientState& c) { if (c.spawned && o.viewers.count(c.entityId)) send(c, p); });
}

// AddActor (13): same layout as the falling block in Gravity.cpp, which a real client accepts. The orb's size comes from the
// actor data entry VALUE (key 15, an Int); if a client version numbers it differently the orb just looks like the smallest one.
vector<uint8_t> addPacket(const Orb& o) {
    vector<uint8_t> p;
    writeVarInt(p, 13);
    writeZigZag64(p, o.id);
    writeVarInt64(p, (uint64_t)o.id);
    writeString(p, "minecraft:xp_orb");
    writeFloat(p, o.x); writeFloat(p, o.y); writeFloat(p, o.z);
    writeFloat(p, o.vx); writeFloat(p, o.vy); writeFloat(p, o.vz);
    writeFloat(p, 0.0f); writeFloat(p, 0.0f);
    writeFloat(p, 0.0f);
    writeFloat(p, 0.0f);
    writeVarInt(p, 0);                          // attributes
    writeVarInt(p, 1);                          // actor data entries
    writeVarInt(p, 15);                         //   key: VALUE
    writeVarInt(p, 2);                          //   variant index: Int
    writeUByte(p, 2);                           //   payload type: Int
    writeZigZag32(p, o.value);
    writeVarInt(p, 0); writeVarInt(p, 0);       // synched properties
    writeVarInt(p, 0);                          // links
    writeBool(p, false);
    return p;
}
vector<uint8_t> removePacket(int64_t id) { vector<uint8_t> p; writeVarInt(p, 14); writeZigZag64(p, id); return p; }
void sendMove(const Orb& o) {
    vector<uint8_t> p;
    writeVarInt(p, 18);
    writeVarInt64(p, (uint64_t)o.id);
    writeUByte(p, o.onGround ? 1 : 0);
    writeFloat(p, o.x); writeFloat(p, o.y); writeFloat(p, o.z);
    writeUByte(p, 0); writeUByte(p, 0); writeUByte(p, 0);
    toViewers(o, p);
}

void updateViewers(Orb& o) {
    const pair<int32_t, int32_t> chunk{(int32_t)floorf(o.x / 16.0f), (int32_t)floorf(o.z / 16.0f)};
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.dimension != o.dim) return;
        const bool had = o.viewers.count(c.entityId) != 0;
        if (c.sentChunks.count(chunk)) { if (!had) { send(c, addPacket(o)); o.viewers.insert(c.entityId); } }
        else if (had) { send(c, removePacket(o.id)); o.viewers.erase(c.entityId); }
    });
}

void removeFromViewers(Orb& o) {
    forEachClient([&](ClientState& c) { if (c.spawned && o.viewers.count(c.entityId)) send(c, removePacket(o.id)); });
    o.viewers.clear();
}

bool solid(float x, float y, float z) { return pointInCollision(x, y, z); }

bool sweepDown(float x, float z, float y0, float y1, float& rest) {
    const int32_t fx = (int32_t)floorf(x), fz = (int32_t)floorf(z);
    for (int32_t c = (int32_t)floorf(y0); c >= (int32_t)floorf(y1); c--) {
        float surface;
        if (collisionSurfaceInCell(fx, c, fz, surface) && y1 < surface && y0 >= surface - 1e-3f) { rest = surface; return true; }
    }
    return false;
}

bool canCollect(const ClientState& c) {
    return c.spawned && c.receivedAuthInput && !c.vit.dead && c.gameMode != gm::Spectator;
}

void step(Orb& o) {
    DimensionScope scope(o.dim);
    // Drift towards the nearest player within 8 blocks.
    const ClientState* target = nullptr;
    float best = 64.0f;
    forEachClient([&](ClientState& c) {
        if (c.dimension != o.dim || !canCollect(c)) return;
        const float dx = c.posX - o.x, dy = (c.posY - 0.72f) - o.y, dz = c.posZ - o.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best) { best = d2; target = &c; }
    });
    if (target) {
        const float dx = target->posX - o.x, dy = (target->posY - 0.72f) - o.y, dz = target->posZ - o.z;
        const float d = sqrtf(best);
        if (d > 0.01f) {
            const float k = (1.0f - d / 8.0f);
            const float pull = k * k * 0.1f;
            o.vx += dx / d * pull; o.vy += dy / d * pull; o.vz += dz / d * pull;
        }
    }
    o.vy -= 0.03f;
    // Horizontal: stop at walls.
    if (solid(o.x + o.vx, o.y + 0.1f, o.z)) o.vx = 0; else o.x += o.vx;
    if (solid(o.x, o.y + 0.1f, o.z + o.vz)) o.vz = 0; else o.z += o.vz;
    // Vertical: land on whatever is below, bump the head on a ceiling.
    const float ny = o.y + o.vy;
    o.onGround = false;
    if (o.vy < 0) {
        float rest;
        if (sweepDown(o.x, o.z, o.y, ny, rest)) { o.y = rest; o.vy = 0; o.onGround = true; }
        else o.y = ny;
    } else if (solid(o.x, ny + 0.3f, o.z)) { o.vy = 0; }
    else o.y = ny;
    if (o.y < -128.0f) { o.value = 0; return; }       // fell out of the world
    const float drag = o.onGround ? 0.6f * 0.98f : 0.98f;
    o.vx *= drag; o.vz *= drag; o.vy *= 0.98f;
}

// Mending (26): one damaged item in hand, off hand or armor takes the experience, two durability per point.
// Returns what is left over.
int mend(ClientState& c, int xp) {
    std::vector<ClientState::ItemStackSlot*> worn;
    const auto consider = [&](ClientState::ItemStackSlot& s) {
        if (s.count && itemrules::damageOf(s) > 0 && toolrules::enchantLevel(s, 26) > 0) worn.push_back(&s);
    };
    consider(c.mainInventory[c.selectedHotbarSlot < 9 ? c.selectedHotbarSlot : 0]);
    consider(c.offhandItem);
    for (auto& a : c.armorItems) consider(a);
    if (worn.empty()) return xp;
    ClientState::ItemStackSlot& item = *worn[size_t(rand()) % worn.size()];
    const int damage = itemrules::damageOf(item), used = std::min(xp, (damage + 1) / 2);
    itemrules::setDamage(item, std::max(0, damage - 2 * used));
    resyncInventory(c);
    sendInventoryContent(serverSocket, c.addr, c, InventoryWindowId::Armor);
    sendInventoryContent(serverSocket, c.addr, c, InventoryWindowId::OffHand);
    flushGamePackets(serverSocket, c.addr, c);
    return xp - used;
}

// True when the orb was collected.
bool tryCollect(Orb& o) {
    if (o.age < 2) return false;
    ClientState* taker = nullptr;
    forEachClient([&](ClientState& c) {
        if (taker || c.dimension != o.dim || !canCollect(c)) return;
        const float feet = c.posY - kEye;
        if (fabsf(c.posX - o.x) > 1.0f || fabsf(c.posZ - o.z) > 1.0f || o.y < feet - 0.6f || o.y > feet + 2.2f) return;
        taker = &c;
    });
    if (!taker) return false;
    experience::add(*taker, mend(*taker, o.value));
    cout << "[Experience] " << taker->displayName << " collected " << o.value << " XP (level " << taker->xpLevel << ")\n";
    return true;
}

void mergeNearby() {
    for (size_t a = 0; a < g_orbs.size(); a++)
        for (size_t b = a + 1; b < g_orbs.size();) {
            Orb& x = g_orbs[a]; Orb& y = g_orbs[b];
            const float dx = x.x - y.x, dy = x.y - y.y, dz = x.z - y.z;
            if (x.dim == y.dim && dx * dx + dy * dy + dz * dz < 0.64f && x.value + y.value <= experience::kMaxOrbPoints * 4) {
                x.value += y.value;
                removeFromViewers(y);
                g_orbs.erase(g_orbs.begin() + long(b));
                g_revision++;
            } else b++;
        }
}

void tickOnce() {
    g_moving = false;
    for (size_t i = 0; i < g_orbs.size();) {
        Orb& o = g_orbs[i];
        o.age++;
        const float ox = o.x, oy = o.y, oz = o.z;
        step(o);
        bool gone = o.value <= 0 || o.age > kLifetimeTicks;
        if (!gone && tryCollect(o)) gone = true;
        if (gone) { removeFromViewers(o); g_orbs.erase(g_orbs.begin() + long(i)); g_revision++; continue; }
        if (o.age % 10 == 1) updateViewers(o);
        if (fabsf(o.x - ox) + fabsf(o.y - oy) + fabsf(o.z - oz) > 0.004f) { sendMove(o); g_moving = true; }
        i++;
    }
    static int n = 0;
    if (++n % 20 == 0) mergeNearby();
}

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag real(float f) { int32_t b; memcpy(&b, &f, 4); return num(5, b); }
float realOf(const Tag& c, const char* k) { const Tag* t = c.get(k); if (!t) return 0; const int32_t b = int32_t(t->i); float f; memcpy(&f, &b, 4); return isfinite(f) ? f : 0; }
int64_t intOf(const Tag& c, const char* k) { const Tag* t = c.get(k); return t ? t->i : 0; }
}  // namespace

void spawn(int dimension, float x, float y, float z, int points) {
    if (points <= 0 || !isfinite(x) || !isfinite(y) || !isfinite(z)) return;
    static const int kSizes[] = {2477, 1237, 617, 307, 149, 73, 37, 17, 7, 3, 1};
    int left = points;
    int made = 0;
    while (left > 0 && made < 200) {
        int v = 1;
        for (int s : kSizes) if (s <= left) { v = s; break; }
        left -= v;
        made++;
        if (g_orbs.size() >= kMaxOrbs) {          // too many: the XP joins an existing orb instead of being lost
            Orb* nearest = nullptr; float best = 1e30f;
            for (Orb& o : g_orbs) { const float d = fabsf(o.x - x) + fabsf(o.z - z) + (o.dim == dimension ? 0 : 1e6f); if (d < best) { best = d; nearest = &o; } }
            if (nearest) nearest->value += v;
            continue;
        }
        Orb o;
        o.id = g_nextId++;
        o.dim = dimension; o.value = v;
        o.x = x + frand(-0.25f, 0.25f); o.y = y; o.z = z + frand(-0.25f, 0.25f);
        o.vx = frand(-0.1f, 0.1f); o.vy = frand(0.1f, 0.25f); o.vz = frand(-0.1f, 0.1f);
        DimensionScope scope(dimension);
        updateViewers(o);
        g_orbs.push_back(std::move(o));
    }
    g_revision++;
}

void tick() { tickOnce(); }     // ONE game tick (the tick system calls this 20 times a second)

bool moving() { return g_moving; }
size_t count() { return g_orbs.size(); }
uint64_t revision() { return g_revision; }

Tag save() {
    Tag list; list.type = 9; list.elemType = 10;
    for (const Orb& o : g_orbs) {
        Tag t; t.type = 10;
        t.fields["V"] = num(3, o.value); t.fields["Dim"] = num(3, o.dim);
        t.fields["x"] = real(o.x); t.fields["y"] = real(o.y); t.fields["z"] = real(o.z);
        t.fields["Age"] = num(3, o.age);
        list.list.push_back(std::move(t));
    }
    return list;
}

void load(const Tag& list) {
    for (const Tag& t : list.list) {
        Orb o;
        o.value = int(intOf(t, "V"));
        o.dim = int(intOf(t, "Dim"));
        o.x = realOf(t, "x"); o.y = realOf(t, "y"); o.z = realOf(t, "z");
        o.age = int(intOf(t, "Age"));
        if (o.value <= 0 || o.value > 1000000 || o.age < 0 || o.dim < 0 || o.dim > 2) { cout << "[Experience] skipped an unreadable saved orb\n"; continue; }
        o.id = g_nextId++;
        g_orbs.push_back(std::move(o));
    }
}

void forgetViewer(int64_t playerEntityId) { for (Orb& o : g_orbs) o.viewers.erase(playerEntityId); }

}  // namespace orbs
