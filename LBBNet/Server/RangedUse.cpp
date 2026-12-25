#include "RangedUse.h"
#include "ItemRules.h"
#include "ProjectileRules.h"
#include "Tick.h"
#include "Survival.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "ToolRules.h"
#include "ToolUse.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/GameMode.h"
#include "../Packets/PlayerInventory.h"
#include "../World/Projectiles.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>

using namespace std;
typedef ClientState::ItemStackSlot Slot;

namespace rangedUse {
namespace {

constexpr float kRad = 3.14159265f / 180.0f;
constexpr int kAssumedDraw = 20;          // LB_RANGED_NO_START

mt19937& rng() { static mt19937 r{random_device{}()}; return r; }

uint8_t selected(const ClientState& s) { return s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0; }
Slot& heldOf(ClientState& s) { return s.mainInventory[selected(s)]; }
int level(const Slot& s, int id) { return toolrules::enchantLevel(s, id); }

void takeOne(ClientState& s, Slot& slot) {
    if (--slot.count == 0) slot = Slot();
    else slot.stackNetworkId = s.nextStackNetworkId++;
}
Slot* findArrow(ClientState& s) {          // hotbar first: it is slots 0..8
    if (s.offhandItem.count && s.offhandItem.name == "minecraft:arrow") return &s.offhandItem;
    for (Slot& slot : s.mainInventory)
        if (slot.count && slot.name == "minecraft:arrow") return &slot;
    return nullptr;
}
void soundAt(const char* name, const ClientState& s, float pitch) { playSoundAt(name, s.posX, s.posY, s.posZ, 1.0f, pitch); }

// A projectile leaving the player's eyes where they look (yaw / pitch turned by the extras), with a little scatter.
projectiles::Launch aim(ClientState& s, float extraYaw, float extraPitch, float speed, projrules::Kind kind) {
    const float yaw = (s.yaw + extraYaw) * kRad, pitch = (s.pitch + extraPitch) * kRad;
    normal_distribution<float> noise(0.0f, 0.0075f);
    projectiles::Launch l;
    l.kind = kind;
    l.dimension = s.dimension;
    l.x = s.posX - cosf(s.yaw * kRad) * 0.16f;
    l.y = s.posY - 0.1f;
    l.z = s.posZ - sinf(s.yaw * kRad) * 0.16f;
    l.vx = (-sinf(yaw) * cosf(pitch) + noise(rng())) * speed;
    l.vy = (-sinf(pitch) + noise(rng())) * speed;
    l.vz = (cosf(yaw) * cosf(pitch) + noise(rng())) * speed;
    l.ownerEntityId = s.entityId;
    l.ownerName = s.displayName;
    l.ownerCreative = gm::isCreative(s.gameMode);
    return l;
}
Slot arrowItem(uint32_t aux) {
    Slot a;
    a.name = "minecraft:arrow"; a.aux = aux; a.count = 1;
    return a;
}

void shootBow(ClientState& s, int draw) {
    const float power = projrules::bowPower(draw);
    if (power <= 0) return;
    const bool creative = gm::isCreative(s.gameMode);
    Slot* ammo = findArrow(s);
    if (!ammo && !creative) return;
    const Slot bow = heldOf(s);
    const uint32_t aux = ammo ? ammo->aux : 0;
    const bool infinite = level(bow, toolrules::kInfinity) > 0 && aux == 0;
    projectiles::Launch l = aim(s, 0, 0, projrules::bowSpeed(power), projrules::Kind::Arrow);
    l.pickup = creative ? 2 : infinite ? 0 : 1;
    if (!creative && !infinite) takeOne(s, *ammo);
    l.baseDamage = projrules::arrowBaseDamage(level(bow, toolrules::kPower));
    l.crit = projrules::bowCrit(power);
    l.punch = level(bow, toolrules::kPunch);
    l.flame = level(bow, toolrules::kFlame);
    l.item = arrowItem(aux);
    projectiles::launch(l);
    tooluse::wearHeld(s, 1);
    soundAt("random.bow", s, 1.0f / (uniform_real_distribution<float>(0, 0.4f)(rng()) + 1.2f) + power * 0.5f);
    resyncInventory(s);
}

void loadCrossbow(ClientState& s, int draw) {
    Slot& bow = heldOf(s);
    if (draw < projrules::crossbowChargeTicks(level(bow, toolrules::kQuickCharge))) return;
    Slot* ammo = findArrow(s);
    const bool creative = gm::isCreative(s.gameMode);
    if (!ammo && !creative) return;
    const uint32_t aux = ammo ? ammo->aux : 0;
    if (!creative) takeOne(s, *ammo);
    itemrules::setChargedItem(bow.nbt, "minecraft:arrow", int(aux));
    bow.stackNetworkId = s.nextStackNetworkId++;
    soundAt("crossbow.loading.end", s, 1.0f);
    resyncInventory(s);
}

void fireCrossbow(ClientState& s) {
    Slot& bow = heldOf(s);
    string name;
    int aux = 0;
    if (!itemrules::chargedItem(bow.nbt, name, aux)) return;
    itemrules::clearChargedItem(bow.nbt);
    bow.stackNetworkId = s.nextStackNetworkId++;
    if (name != "minecraft:arrow" && name != "arrow") {
        cout << "[Projectile] crossbow loaded with " << name << " (not supported): fired as an arrow\n";
        aux = 0;
    }
    const bool multishot = level(bow, toolrules::kMultishot) > 0;
    const int pierce = level(bow, toolrules::kPiercing);
    for (int i = 0; i < (multishot ? 3 : 1); i++) {
        const float turn = i == 0 ? 0.0f : i == 1 ? 10.0f : -10.0f;
        projectiles::Launch l = aim(s, turn, 0, projrules::crossbowSpeed(), projrules::Kind::Arrow);
        l.baseDamage = 2.0f;
        l.crit = true;
        l.pierce = pierce;
        l.pickup = i == 0 ? (gm::isCreative(s.gameMode) ? 2 : 1) : 0;
        l.item = arrowItem(uint32_t(aux < 0 ? 0 : aux));
        projectiles::launch(l);
    }
    tooluse::wearHeld(s, 1);
    soundAt("crossbow.shoot", s, 1.0f);
    resyncInventory(s);
}

void throwTrident(ClientState& s, int draw) {
    if (draw < projrules::tridentMinDrawTicks()) return;
    Slot& held = heldOf(s);
    if (const int riptide = level(held, toolrules::kRiptide)) {      // launches the player, only when wet
        if (!survival::isWet(s)) return;
        const float yaw = s.yaw * kRad, pitch = s.pitch * kRad, power = 0.75f * float(1 + riptide);
        vector<uint8_t> p;
        writeVarInt(p, 40);                          // SetActorMotion
        writeVarInt64(p, 1);
        writeFloat(p, -sinf(yaw) * cosf(pitch) * power);
        writeFloat(p, -sinf(pitch) * power);
        writeFloat(p, cosf(yaw) * cosf(pitch) * power);
        writeVarInt64(p, 0);
        queueGamePacket(s, p);
        flushGamePackets(serverSocket, s.addr, s);
        s.vit.fallDistance = 0;
        soundAt("item.trident.riptide_1", s, 1.0f);
        tooluse::wearHeld(s, 1);
        resyncInventory(s);
        return;
    }
    const bool creative = gm::isCreative(s.gameMode);
    Slot copy = held;
    copy.count = 1;
    if (!creative && itemrules::nbtInt(copy.nbt, "Unbreakable") == 0) {
        const int damage = itemrules::damageOf(copy) + 1;
        if (damage >= itemrules::maxDurability("trident")) {
            held = Slot();
            soundAt("random.break", s, 0.9f);
            resyncInventory(s);
            return;
        }
        itemrules::setDamage(copy, damage);
    }
    projectiles::Launch l = aim(s, 0, 0, projrules::tridentSpeed(), projrules::Kind::Trident);
    l.baseDamage = projrules::tridentDamage();
    l.loyalty = level(copy, toolrules::kLoyalty);
    l.pickup = creative ? 2 : 1;
    l.item = copy;
    if (!creative) held = Slot();
    projectiles::launch(l);
    soundAt("item.trident.throw", s, 1.0f);
    resyncInventory(s);
}

void throwItem(ClientState& s, const projrules::Throwable& t) {
    const uint64_t now = ticking::gameTick();
    if (t.kind == projrules::Kind::EnderPearl) {
        if (s.ranged.pearlUntilTick > now) return;
        s.ranged.pearlUntilTick = now + uint64_t(t.cooldownTicks);
    } else {
        if (s.ranged.nextThrowTick > now) return;
        s.ranged.nextThrowTick = now + uint64_t(t.cooldownTicks);
    }
    projectiles::Launch l = aim(s, 0, t.pitchOffsetDeg, t.speed, t.kind);
    l.pickup = 0;
    l.item.name = t.item;
    l.item.aux = heldOf(s).aux;
    l.item.count = 1;
    if (!gm::isCreative(s.gameMode)) takeOne(s, heldOf(s));
    projectiles::launch(l);
    soundAt("random.bow", s, 0.5f);
    resyncInventory(s);
}

bool drawn(const string& name) { return name == "minecraft:bow" || name == "minecraft:crossbow" || name == "minecraft:trident"; }
bool loadedCrossbow(const Slot& s) {
    string name;
    int aux;
    return s.name == "minecraft:crossbow" && itemrules::chargedItem(s.nbt, name, aux);
}

}  // namespace

bool onUse(ClientState& s) {
    const Slot& held = heldOf(s);
    if (!s.spawned || held.count == 0) return false;
    const bool cannot = s.vit.dead || s.gameMode == gm::Spectator;
    if (const projrules::Throwable* t = projrules::throwableFor(held.name)) {
        if (!cannot) throwItem(s, *t);
        return true;
    }
    if (cannot || !drawn(held.name)) return false;
    if (loadedCrossbow(held)) {
        cancelDraw(s);
        fireCrossbow(s);
        return true;
    }
    s.ranged.active = true;
    s.ranged.startTick = ticking::gameTick();
    s.ranged.item = held.name;
    s.ranged.slot = selected(s);
    return false;
}

bool onRelease(ClientState& s) {
    const Slot& held = heldOf(s);
    if (!s.spawned || s.vit.dead || s.gameMode == gm::Spectator || held.count == 0 || !drawn(held.name) || loadedCrossbow(held)) {
        cancelDraw(s);
        return false;
    }
    int draw = kAssumedDraw;
    if (s.ranged.active) {
        if (s.ranged.item != held.name || s.ranged.slot != selected(s)) { cancelDraw(s); return false; }
        draw = int(ticking::gameTick() - s.ranged.startTick);
    } else {
        const char* env = getenv("LB_RANGED_NO_START");
        if (!env || string(env) != "1") {
            static bool logged = false;
            if (!logged) {
                logged = true;
                cout << "[Projectile] " << s.displayName << " released a " << held.name
                     << " but no draw start was received: refused (LB_RANGED_NO_START=1 assumes a full draw; logged once)\n";
            }
            return false;
        }
    }
    const string item = held.name;
    if (item == "minecraft:bow") shootBow(s, draw);
    else if (item == "minecraft:crossbow") loadCrossbow(s, draw);
    else throwTrident(s, draw);
    cancelDraw(s);
    return true;
}

void cancelDraw(ClientState& s) {
    s.ranged.active = false;
    s.ranged.item.clear();
}

}  // namespace rangedUse
