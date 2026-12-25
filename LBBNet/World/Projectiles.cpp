#include "Projectiles.h"
#include "BlockCollision.h"
#include "Dimension.h"
#include "ExperienceOrbs.h"
#include "ItemEntities.h"
#include "WorldEdits.h"
#include "../Server/Effects.h"
#include "../Server/ToolRules.h"
#include "../Server/Weather.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GameMode.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/PlayerInventory.h"
#include "../Server/Survival.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>
#include <set>
#include <vector>

using namespace std;
using projrules::Kind;
typedef ClientState::ItemStackSlot Slot;

namespace projectiles {
namespace {

constexpr float kEye = 1.62f;
constexpr float kStep = 0.2f;              // longest sub-step of the block sweep
constexpr float kSink = 0.05f;             // how far a stuck arrow sits inside its block
constexpr int kOwnerGraceTicks = 5;
constexpr int kMaxAgeTicks = 1200;
constexpr int kPickupDelayTicks = 7;
constexpr size_t kMaxSaved = 2000;
constexpr float kPi = 3.14159265f;

struct Proj : Launch {
    int64_t id = 0;
    float dx = 0, dy = -1, dz = 0;         // last flight direction (unit): rotation, and where a stuck tip points
    bool inGround = false, dealtDamage = false, returning = false;
    int age = 0, stuckTicks = 0;
    set<int64_t> hit, viewers;             // entity ids
};
vector<Proj> g_list;
int64_t g_nextId = 4000000;                // orbs use 3000000+
uint64_t g_revision = 0;

mt19937& rng() { static mt19937 r{random_device{}()}; return r; }
int roll(int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng()); }

struct KindName { Kind kind; const char* saved; const char* entity; };
const KindName kKinds[] = {       // entity type strings UNVERIFIED against a real client
    {Kind::Arrow, "arrow", "minecraft:arrow"},          {Kind::Trident, "trident", "minecraft:thrown_trident"},
    {Kind::Snowball, "snowball", "minecraft:snowball"}, {Kind::Egg, "egg", "minecraft:egg"},
    {Kind::EnderPearl, "ender_pearl", "minecraft:ender_pearl"}, {Kind::XpBottle, "xp_bottle", "minecraft:xp_bottle"},
    {Kind::SplashPotion, "splash_potion", "minecraft:splash_potion"},
    {Kind::LingeringPotion, "lingering_potion", "minecraft:lingering_potion"},
};
const KindName& nameOf(Kind k) {
    for (const KindName& n : kKinds) if (n.kind == k) return n;
    return kKinds[0];
}
bool sticks(Kind k) { return k == Kind::Arrow || k == Kind::Trident; }
bool potion(Kind k) { return k == Kind::SplashPotion || k == Kind::LingeringPotion; }

// ------------------------------------------------------------------ packets
void send(ClientState& c, const vector<uint8_t>& p) {
    queueGamePacket(c, p);
    flushGamePackets(serverSocket, c.addr, c);
}
float yawOf(const Proj& p) { return atan2f(-p.dx, p.dz) * 180.0f / kPi; }
float pitchOf(const Proj& p) { return -atan2f(p.dy, hypotf(p.dx, p.dz)) * 180.0f / kPi; }
uint8_t angleByte(float deg) { return uint8_t(int(floorf(deg / 360.0f * 256.0f)) & 0xFF); }

// AddActor (13): the orb's layout (ExperienceOrbs.cpp) with no actor data entries.
vector<uint8_t> addPacket(const Proj& o) {
    vector<uint8_t> p;
    writeVarInt(p, 13);
    writeZigZag64(p, o.id);
    writeVarInt64(p, uint64_t(o.id));
    writeString(p, nameOf(o.kind).entity);
    writeFloat(p, o.x); writeFloat(p, o.y); writeFloat(p, o.z);
    writeFloat(p, o.vx); writeFloat(p, o.vy); writeFloat(p, o.vz);
    writeFloat(p, pitchOf(o)); writeFloat(p, yawOf(o));
    writeFloat(p, yawOf(o));
    writeFloat(p, yawOf(o));
    writeVarInt(p, 0);                          // attributes
    writeVarInt(p, potion(o.kind) ? 1 : 0);     // actor data entries
    if (potion(o.kind)) {                       //   AUX_VALUE_DATA (36, Short): the bottle's colour
        writeVarInt(p, 36); writeVarInt(p, 1); writeUByte(p, 1); writeShort(p, int16_t(o.item.aux));
    }
    writeVarInt(p, 0); writeVarInt(p, 0);       // synched properties
    writeVarInt(p, 0);                          // links
    writeBool(p, false);
    return p;
}
vector<uint8_t> removePacket(int64_t id) { vector<uint8_t> p; writeVarInt(p, 14); writeZigZag64(p, id); return p; }
void sendMove(const Proj& o) {
    vector<uint8_t> p;
    writeVarInt(p, 18);                         // MoveActorAbsolute
    writeVarInt64(p, uint64_t(o.id));
    writeUByte(p, o.inGround ? 1 : 0);
    writeFloat(p, o.x); writeFloat(p, o.y); writeFloat(p, o.z);
    writeUByte(p, angleByte(pitchOf(o))); writeUByte(p, angleByte(yawOf(o))); writeUByte(p, angleByte(yawOf(o)));
    forEachClient([&](ClientState& c) { if (c.spawned && o.viewers.count(c.entityId)) send(c, p); });
}
void updateViewers(Proj& o) {
    const pair<int32_t, int32_t> chunk{int32_t(floorf(o.x / 16.0f)), int32_t(floorf(o.z / 16.0f))};
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.dimension != o.dimension) return;
        const bool had = o.viewers.count(c.entityId) != 0;
        if (c.sentChunks.count(chunk)) { if (!had) { send(c, addPacket(o)); o.viewers.insert(c.entityId); } }
        else if (had) { send(c, removePacket(o.id)); o.viewers.erase(c.entityId); }
    });
}
void removeFromViewers(Proj& o) {
    forEachClient([&](ClientState& c) { if (c.spawned && o.viewers.count(c.entityId)) send(c, removePacket(o.id)); });
    o.viewers.clear();
}
void sound(const char* name, const Proj& p) { playSoundAt(name, p.x, p.y, p.z, 1.0f, 1.0f); }

// ------------------------------------------------------------------ helpers
ClientState* clientById(int64_t id) {
    ClientState* found = nullptr;
    if (id != 0) forEachClient([&](ClientState& c) { if (c.entityId == id) found = &c; });
    return found;
}
// The owner, if still there to act for: connected, alive, in the projectile's dimension.
ClientState* presentOwner(const Proj& p) {
    ClientState* c = clientById(p.ownerEntityId);
    return c && c->spawned && !c->vit.dead && c->dimension == p.dimension ? c : nullptr;
}
void setDirection(Proj& p, float x, float y, float z) {
    const float l = sqrtf(x * x + y * y + z * z);
    if (l > 1e-4f) { p.dx = x / l; p.dy = y / l; p.dz = z / l; }
}
// Puts the whole stack (NBT, damage) into the first free slot. False: inventory full.
bool giveStack(ClientState& c, const Slot& item) {
    for (Slot& s : c.mainInventory) {
        if (s.count != 0) continue;
        s = item;
        s.stackNetworkId = c.nextStackNetworkId++;
        return true;
    }
    return false;
}
bool giveItem(ClientState& c, const Proj& p) {
    if (p.kind == Kind::Trident) return giveStack(c, p.item);
    ResolvedItem ri;
    if (!resolveItemName(p.item.name, int(p.item.aux), ri)) {
        cout << "[Projectile] unknown item " << p.item.name << ": left where it is\n";
        return false;
    }
    return addItemToInventory(c, ri, p.item.count) > 0;
}
void dropItem(const Proj& p) {
    if (p.pickup != 1 || p.item.count == 0) return;       // creative shots never turn into items
    Slot s = p.item;
    s.stackNetworkId = 0;
    spawnDroppedItem(s, p.x, p.y, p.z, 0, 0, 0, 500);
}

// ------------------------------------------------------------------ ender pearl, experience bottle
void teleportOwner(const Proj& p) {
    ClientState* o = presentOwner(p);
    if (!o || o->gameMode == gm::Spectator) return;
    float feet = p.y;
    for (int raised = 0; pointInCollision(p.x, feet, p.z); raised++) {
        if (raised == 3) { cout << "[Projectile] ender pearl of " << o->displayName << " landed inside blocks: no teleport\n"; return; }
        feet += 1.0f;
    }
    o->posX = p.x; o->posY = feet + kEye; o->posZ = p.z;
    o->deltaX = o->deltaY = o->deltaZ = 0;
    auto movePacket = [&](int64_t runtimeId) {        // MovePlayer in teleport mode (order: buildMovePlayer). UNVERIFIED
        vector<uint8_t> pk;
        writeVarInt(pk, 19);
        writeVarInt64(pk, uint64_t(runtimeId));
        writeFloat(pk, o->posX); writeFloat(pk, o->posY); writeFloat(pk, o->posZ);
        writeFloat(pk, o->pitch); writeFloat(pk, o->yaw); writeFloat(pk, o->headYaw);
        writeUByte(pk, 2);                              // mode: teleport
        writeBool(pk, false);                           // on ground
        writeVarInt64(pk, 0);                           // ridden runtime id
        writeBool(pk, false);                           // teleport data: absent
        writeVarInt64(pk, o->lastAuthInputTick);
        return pk;
    };
    send(*o, movePacket(1));                            // the player knows itself as runtime id 1
    // onTeleport forgets the fall but also grants a damage-free grace period, which would swallow the pearl's own damage
    // (and make pearls an invulnerability button): the grace the player had before is put back.
    const int grace = o->vit.graceTicks;
    survival::onTeleport(*o);
    o->vit.graceTicks = grace;
    const vector<uint8_t> seen = movePacket(o->entityId);
    forEachViewer([&](ClientState& other) { if (&other != o && other.spawned) send(other, seen); });
    playSoundAt("mob.endermen.portal", o->posX, feet, o->posZ, 1.0f, 1.0f);
    if (survival::canTakeDamage(*o)) survival::hurt(*o, survival::Cause::Fall, 5.0f);
}
// Pearl, bottle and potions: what happens where they end, against a block or a player.
void burst(const Proj& p, ClientState* direct = nullptr) {
    if (p.kind == Kind::SplashPotion) effects::splash(p.dimension, p.x, p.y, p.z, p.item.aux, p.ownerEntityId, direct);
    else if (p.kind == Kind::LingeringPotion) effects::cloud(p.dimension, p.x, p.y, p.z, p.item.aux, p.ownerEntityId);
    else if (p.kind == Kind::EnderPearl) teleportOwner(p);
    else if (p.kind == Kind::XpBottle) {
        orbs::spawn(p.dimension, p.x, p.y, p.z, 3 + roll(0, 4) + roll(0, 4));
        sound("random.glass", p);
    }
}

// ------------------------------------------------------------------ hits
// Segment p -> p + v against the player's box. t in [0, 1] is where it enters.
bool segmentBox(const Proj& p, const ClientState& c, float half, float& t) {
    const float feet = c.posY - kEye;
    const float lo[3] = {c.posX - 0.3f - half, feet - half, c.posZ - 0.3f - half};
    const float hi[3] = {c.posX + 0.3f + half, feet + 1.8f + half, c.posZ + 0.3f + half};
    const float o[3] = {p.x, p.y, p.z}, d[3] = {p.vx, p.vy, p.vz};
    float t0 = 0.0f, t1 = 1.0f;
    for (int a = 0; a < 3; a++) {
        if (fabsf(d[a]) < 1e-7f) { if (o[a] < lo[a] || o[a] > hi[a]) return false; continue; }
        float n = (lo[a] - o[a]) / d[a], f = (hi[a] - o[a]) / d[a];
        if (n > f) swap(n, f);
        t0 = max(t0, n); t1 = min(t1, f);
        if (t0 > t1) return false;
    }
    t = t0;
    return true;
}
ClientState* nearestPlayerHit(const Proj& p, float limit, float& best) {
    if (p.dealtDamage) return nullptr;         // a trident that has hit falls through everybody
    const float half = projrules::flightOf(p.kind).halfSize;
    ClientState* found = nullptr;
    best = limit;
    forEachClient([&](ClientState& c) {
        if (c.dimension != p.dimension || !c.spawned || c.vit.dead || c.gameMode == gm::Spectator) return;
        const bool owner = c.entityId == p.ownerEntityId;
        if (owner && p.age <= kOwnerGraceTicks) return;
        if (!owner && p.mobType.empty() && !survival::pvpEnabled()) return;
        if (p.hit.count(c.entityId)) return;
        float t;
        if (segmentBox(p, c, half, t) && t <= best) { best = t; found = &c; }
    });
    return found;
}
void bounce(Proj& p) {
    p.vx *= -0.01f; p.vy *= -0.1f; p.vz *= -0.01f;
    p.dealtDamage = true;
}
// Damage, knockback and fire of an arrow or trident that reached `victim`.
void damagePlayer(Proj& p, ClientState& victim) {
    ClientState* owner = clientById(p.ownerEntityId);
    float amount = p.baseDamage;
    if (p.kind == Kind::Arrow) {
        const float speed = sqrtf(p.vx * p.vx + p.vy * p.vy + p.vz * p.vz);
        int d = projrules::arrowHitDamage(speed, p.baseDamage, false, 0);
        if (p.crit) d = projrules::arrowHitDamage(speed, p.baseDamage, true, roll(0, d / 2 + 1));
        amount = float(d);
    }
    if (p.kind == Kind::Trident) {
        if (const int impaling = toolrules::enchantLevel(p.item, 29); impaling && survival::isWet(victim)) amount += 2.5f * float(impaling);
        if (toolrules::enchantLevel(p.item, 32) && weather::thundering() && p.dimension == kOverworld)
            weather::strikeAt(int32_t(floorf(victim.posX)), int32_t(floorf(victim.posY - kEye)), int32_t(floorf(victim.posZ)));
    }
    const auto cause = p.kind == Kind::Arrow ? survival::Cause::Arrow : survival::Cause::Trident;
    const float done = p.mobType.empty() ? survival::hurt(victim, cause, amount, owner)
                                         : survival::hurtByMob(victim, cause, amount, p.mobType);
    if (done <= 0 || victim.vit.dead) return;
    if (p.kind == Kind::Arrow && p.item.aux > 0) {      // tipped arrow: potion (data - 1), an eighth of the time
        const int frames = victim.vit.hurtTicks;
        const float last = victim.vit.lastDamage;
        victim.vit.hurtTicks = 0;                       // the arrow's own frames must not swallow instant damage
        effects::applyPotion(victim, owner, p.item.aux - 1, 0.125f, 1.0f);
        victim.vit.hurtTicks = frames;
        victim.vit.lastDamage = last;
        if (victim.vit.dead) return;
    }
    float kx = p.vx, kz = p.vz;
    if (hypotf(kx, kz) < 0.01f) {
        kx = victim.posX - (owner ? owner->posX : p.x);
        kz = victim.posZ - (owner ? owner->posZ : p.z);
    }
    survival::knockBackAlong(victim, kx, kz, projrules::punchStrength(p.punch));
    if (p.flame > 0) survival::ignite(victim, projrules::flameTicks());
}
enum class After { Remove, Stop, Pierce };
After hitPlayer(Proj& p, ClientState& victim) {
    if (p.kind == Kind::EnderPearl || p.kind == Kind::XpBottle || potion(p.kind)) { burst(p, &victim); return After::Remove; }
    if (p.kind == Kind::Trident) {             // never removed: it is somebody's item
        if (survival::damageEnabled()) damagePlayer(p, victim);
        sound("item.trident.hit", p);
        bounce(p);
        g_revision++;
        return After::Stop;
    }
    if (!survival::damageEnabled()) return After::Remove;
    if (p.kind == Kind::Snowball || p.kind == Kind::Egg) {
        if (survival::pvpEnabled() && survival::canTakeDamage(victim)) {
            survival::knockBackAlong(victim, p.vx, p.vz, 0.4f);
            survival::hurtAnimation(victim);
        }
        return After::Remove;
    }
    damagePlayer(p, victim);
    sound("random.bowhit", p);
    if (p.pierce <= 0) return After::Remove;
    p.pierce--;
    p.hit.insert(victim.entityId);
    return After::Pierce;
}

// ------------------------------------------------------------------ one step
// (x, y, z) is the last free point before the block. True: the projectile is gone.
bool land(Proj& p, float x, float y, float z) {
    p.x = x; p.y = y; p.z = z;
    if (!sticks(p.kind)) { burst(p); return true; }
    setDirection(p, p.vx, p.vy, p.vz);
    p.x += p.dx * kSink; p.y += p.dy * kSink; p.z += p.dz * kSink;
    p.vx = p.vy = p.vz = 0;
    p.inGround = true;
    p.stuckTicks = 0;
    p.crit = false;
    g_revision++;
    if (p.kind == Kind::Arrow) sound("random.bowhit", p);
    return false;
}

bool fly(Proj& p) {
    const float length = sqrtf(p.vx * p.vx + p.vy * p.vy + p.vz * p.vz);
    const int steps = max(1, int(ceilf(length / kStep)));
    auto inside = [&](float t) { return pointInCollision(p.x + p.vx * t, p.y + p.vy * t, p.z + p.vz * t); };
    bool blocked = inside(0.0f);
    float tBlock = 0.0f;
    for (int i = 1; i <= steps && !blocked; i++) {
        float hi = float(i) / float(steps);
        if (!inside(hi)) continue;
        float lo = float(i - 1) / float(steps);
        for (int k = 0; k < 8; k++) {          // close in on the face, so that a stuck tip really is in the block
            const float mid = (lo + hi) * 0.5f;
            if (inside(mid)) hi = mid; else lo = mid;
        }
        tBlock = lo;
        blocked = true;
    }
    for (;;) {
        float t;
        ClientState* victim = nearestPlayerHit(p, blocked ? tBlock : 1.0f, t);
        if (!victim) break;
        const float sx = p.x, sy = p.y, sz = p.z;
        p.x += p.vx * t; p.y += p.vy * t; p.z += p.vz * t;
        const After after = hitPlayer(p, *victim);
        if (after == After::Remove) return true;
        if (after == After::Stop) return false;
        p.x = sx; p.y = sy; p.z = sz;          // piercing: look further along the same segment
    }
    if (blocked) return land(p, p.x + p.vx * tBlock, p.y + p.vy * tBlock, p.z + p.vz * tBlock);

    p.x += p.vx; p.y += p.vy; p.z += p.vz;
    const projrules::Flight f = projrules::flightOf(p.kind);
    const string at = trueBlockAt(int32_t(floorf(p.x)), int32_t(floorf(p.y)), int32_t(floorf(p.z)));
    const float drag = at.find("water") != string::npos ? f.dragWater : f.drag;
    p.vx *= drag; p.vy *= drag; p.vz *= drag;
    p.vy -= f.gravity;
    setDirection(p, p.vx, p.vy, p.vz);
    return false;
}

// Any living player touching a stuck arrow or trident. True: collected.
bool tryPickup(Proj& p) {
    if (p.pickup == 0 || p.stuckTicks < kPickupDelayTicks) return false;
    bool taken = false;
    forEachClient([&](ClientState& c) {
        if (taken || c.dimension != p.dimension || !c.spawned || c.vit.dead || c.gameMode == gm::Spectator) return;
        const float feet = c.posY - kEye;
        // Half a block below the feet counts: an arrow stuck in the floor sits just under its surface.
        if (fabsf(c.posX - p.x) > 1.0f || fabsf(c.posZ - p.z) > 1.0f || p.y < feet - 0.5f || p.y > feet + 1.8f) return;
        if (c.gameMode == gm::Creative) { taken = true; return; }
        if (p.pickup == 2 || !giveItem(c, p)) return;
        taken = true;
        resyncInventory(c);
    });
    return taken;
}

bool stepReturn(Proj& p) {
    ClientState* o = presentOwner(p);
    if (!o) { dropItem(p); return true; }
    const float tx = o->posX - p.x, ty = o->posY - p.y, tz = o->posZ - p.z;
    const float d = sqrtf(tx * tx + ty * ty + tz * tz);
    const float pull = d > 1e-4f ? 0.05f * float(p.loyalty) / d : 0.0f;
    p.vx = p.vx * 0.95f + tx * pull; p.vy = p.vy * 0.95f + ty * pull; p.vz = p.vz * 0.95f + tz * pull;
    // Closest point of this tick's movement to the owner, so a fast trident cannot fly past between two ticks.
    const float v2 = p.vx * p.vx + p.vy * p.vy + p.vz * p.vz;
    const float t = v2 > 0 ? max(0.0f, min(1.0f, (tx * p.vx + ty * p.vy + tz * p.vz) / v2)) : 0.0f;
    const float cx = tx - p.vx * t, cy = ty - p.vy * t, cz = tz - p.vz * t;
    p.x += p.vx; p.y += p.vy; p.z += p.vz;
    setDirection(p, p.vx, p.vy, p.vz);
    if (cx * cx + cy * cy + cz * cz > 1.5f * 1.5f) return false;
    if (p.pickup == 1) {                       // a creative thrower still holds the trident
        if (giveStack(*o, p.item)) resyncInventory(*o);
        else { p.x = o->posX; p.y = o->posY - 1.0f; p.z = o->posZ; dropItem(p); }
    }
    return true;
}

// ONE tick of one projectile. True: remove it.
bool step(Proj& p) {
    p.age++;
    if (p.returning) return stepReturn(p);
    const bool belowWorld = p.y < float(dimensionMinY() - 64);
    if (p.kind == Kind::Trident && p.loyalty > 0 && (p.dealtDamage || (p.inGround && p.stuckTicks > 4) || belowWorld)) {
        p.returning = true;
        p.inGround = false;
        return stepReturn(p);
    }
    if (belowWorld) return true;
    if (!p.inGround) return p.age > kMaxAgeTicks || fly(p);

    p.stuckTicks++;
    if (p.stuckTicks % 5 == 0 && !pointInCollision(p.x + p.dx * 0.1f, p.y + p.dy * 0.1f, p.z + p.dz * 0.1f)) {
        p.inGround = false;                    // the block went away: fall
        p.stuckTicks = 0;
        p.age = 0;
        g_revision++;
        return false;
    }
    if (p.kind == Kind::Arrow && p.stuckTicks >= projrules::arrowDespawnTicks()) return true;
    return p.stuckTicks % 2 == 0 && tryPickup(p);
}

// ------------------------------------------------------------------ saving
Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag real(float f) { int32_t b; memcpy(&b, &f, 4); return num(5, b); }
Tag bytes(uint8_t type, const string& v) { Tag t; t.type = type; t.s = v; return t; }

bool readInt(const Tag& c, const char* k, int64_t lo, int64_t hi, int& out) {
    const Tag* t = c.get(k);
    if (!t || t->type < 1 || t->type > 4 || t->i < lo || t->i > hi) return false;
    out = int(t->i);
    return true;
}
bool readReal(const Tag& c, const char* k, float limit, float& out) {
    const Tag* t = c.get(k);
    if (!t || t->type != 5) return false;
    const int32_t b = int32_t(t->i);
    memcpy(&out, &b, 4);
    return isfinite(out) && fabsf(out) <= limit;
}

bool fromTag(const Tag& t, Proj& p) {
    const Tag* kind = t.get("Kind");
    const Tag* name = t.get("ItemName");
    const Tag* nbt = t.get("ItemNbt");
    if (t.type != 10 || !kind || kind->type != 8 || !name || name->type != 8 || name->s.empty() || !nbt || nbt->type != 7) return false;
    bool known = false;
    for (const KindName& k : kKinds) if (kind->s == k.saved) { p.kind = k.kind; known = true; }
    int stuck = 0, crit = 0, aux = 0, count = 0;
    float vx = 0, vy = 0, vz = 0;
    if (!known || !readInt(t, "Dim", 0, 2, p.dimension) || !readReal(t, "x", 3e7f, p.x) || !readReal(t, "y", 1e5f, p.y) ||
        !readReal(t, "z", 3e7f, p.z) || !readReal(t, "vx", 20, vx) || !readReal(t, "vy", 20, vy) || !readReal(t, "vz", 20, vz) ||
        !readInt(t, "Age", 0, 1000000, p.age) || !readInt(t, "Stuck", 0, 1, stuck) || !readInt(t, "StuckTicks", 0, 100000000, p.stuckTicks) ||
        !readReal(t, "Base", 1000, p.baseDamage) || !readInt(t, "Crit", 0, 1, crit) || !readInt(t, "Punch", 0, 255, p.punch) ||
        !readInt(t, "Flame", 0, 255, p.flame) || !readInt(t, "Pierce", 0, 255, p.pierce) || !readInt(t, "Loyalty", 0, 255, p.loyalty) ||
        !readInt(t, "Pickup", 0, 2, p.pickup) || !readInt(t, "ItemAux", 0, 0x7FFFFFFF, aux) || !readInt(t, "ItemCount", 1, 64, count))
        return false;
    p.crit = crit != 0;
    if (const Tag* m = t.get("Mob"); m && m->type == 8) p.mobType = m->s;
    p.inGround = stuck != 0 && sticks(p.kind);
    if (p.inGround) setDirection(p, vx, vy, vz);       // a stuck projectile is saved with its direction in vx/vy/vz
    else { p.vx = vx; p.vy = vy; p.vz = vz; setDirection(p, vx, vy, vz); }
    p.loyalty = 0;                                     // the owner is not saved: nobody to return to
    p.item.name = name->s;
    p.item.aux = uint32_t(aux);
    p.item.count = uint16_t(count);
    p.item.nbt = nbt->s;
    return true;
}

}  // namespace

void launch(const Launch& l) {
    if (!isfinite(l.x) || !isfinite(l.y) || !isfinite(l.z) || !isfinite(l.vx) || !isfinite(l.vy) || !isfinite(l.vz)) {
        cout << "[Projectile] refused a launch with a non-finite position or speed\n";
        return;
    }
    Proj p;
    static_cast<Launch&>(p) = l;
    if (p.ownerCreative && p.pickup == 1) p.pickup = 2;
    p.id = g_nextId++;
    setDirection(p, p.vx, p.vy, p.vz);
    DimensionScope scope(p.dimension);
    updateViewers(p);
    g_list.push_back(std::move(p));
    g_revision++;
}

void tick() {
    for (size_t i = 0; i < g_list.size();) {
        Proj& p = g_list[i];
        DimensionScope scope(p.dimension);
        const float ox = p.x, oy = p.y, oz = p.z;
        if (step(p)) {
            removeFromViewers(p);
            g_list.erase(g_list.begin() + long(i));
            g_revision++;
            continue;
        }
        if (p.age % 10 == 1) updateViewers(p);
        if (p.x != ox || p.y != oy || p.z != oz) sendMove(p);
        i++;
    }
}

bool moving() {
    for (const Proj& p : g_list) if (!p.inGround) return true;
    return false;
}
size_t count() { return g_list.size(); }
uint64_t revision() { return g_revision; }
void forgetViewer(int64_t playerEntityId) { for (Proj& p : g_list) p.viewers.erase(playerEntityId); }
void forgetAll() { g_list.clear(); g_revision++; }

Tag save() {
    Tag list; list.type = 9; list.elemType = 10;
    for (const Proj& p : g_list) {
        Tag t; t.type = 10;
        t.fields["Kind"] = bytes(8, nameOf(p.kind).saved);
        t.fields["Dim"] = num(3, p.dimension);
        t.fields["x"] = real(p.x); t.fields["y"] = real(p.y); t.fields["z"] = real(p.z);
        t.fields["vx"] = real(p.inGround ? p.dx : p.vx);
        t.fields["vy"] = real(p.inGround ? p.dy : p.vy);
        t.fields["vz"] = real(p.inGround ? p.dz : p.vz);
        t.fields["Age"] = num(3, p.age);
        t.fields["Stuck"] = num(1, p.inGround);
        t.fields["StuckTicks"] = num(3, p.stuckTicks);
        t.fields["Base"] = real(p.baseDamage);
        t.fields["Crit"] = num(1, p.crit);
        t.fields["Punch"] = num(3, p.punch); t.fields["Flame"] = num(3, p.flame);
        t.fields["Pierce"] = num(3, p.pierce); t.fields["Loyalty"] = num(3, p.loyalty);
        t.fields["Pickup"] = num(3, p.pickup);
        t.fields["ItemName"] = bytes(8, p.item.name);
        t.fields["ItemAux"] = num(3, p.item.aux);
        t.fields["ItemCount"] = num(3, p.item.count);
        t.fields["ItemNbt"] = bytes(7, p.item.nbt);
        if (!p.mobType.empty()) t.fields["Mob"] = bytes(8, p.mobType);
        list.list.push_back(std::move(t));
    }
    return list;
}

void load(const Tag& list) {
    if (list.type != 9) { cout << "[Projectile] saved projectiles are not a list: ignored\n"; return; }
    for (const Tag& t : list.list) {
        if (g_list.size() >= kMaxSaved) { cout << "[Projectile] too many saved projectiles: the rest is skipped\n"; break; }
        Proj p;
        if (!fromTag(t, p)) { cout << "[Projectile] skipped an unreadable saved projectile\n"; continue; }
        p.id = g_nextId++;
        g_list.push_back(std::move(p));
    }
}

}  // namespace projectiles
