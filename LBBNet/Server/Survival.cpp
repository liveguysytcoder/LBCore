#include "../World/ImportedWorld.h"
#include "Experience.h"
#include "Crafting.h"
#include "Survival.h"
#include "Effects.h"
#include "ItemRules.h"
#include "Weather.h"
#include "ToolRules.h"
#include "ToolUse.h"
#include "RangedUse.h"
#include "../../Config/Config.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/GameMode.h"
#include "../Packets/InventoryContentPacket.h"
#include "../Packets/Multiplayer.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/SetEntityDataPacket.h"
#include "../Packets/UpdateAttributesPacket.h"
#include "../World/BlockCollision.h"
#include "../World/Dimension.h"
#include "../World/ItemEntities.h"
#include "../World/Liquids.h"
#include "../World/WorldEdits.h"
#include "../../LBNet/Server/Server.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <set>

using namespace std;

namespace survival {

namespace {

constexpr float kEyeHeight = 1.62f;
std::string g_mobKiller;                          // set only while hurtByMob() runs
constexpr int kMaxAir = 300;
constexpr int kHurtFrames = 10;                   // half a second
constexpr int kJoinGraceTicks = 60;               // three seconds without damage after joining / respawning / moving
constexpr float kReach = 6.0f;                    // blocks; vanilla is 3, the rest is lag

struct CauseInfo {
    bool armor;               // armor and toughness reduce it
    bool bypassesFrames;      // invulnerability frames and the grace period do not apply
    bool survivalOnly;        // creative / spectator players are immune (only /kill gets through)
    const char* deathKey;     // translation key of the death message
};
// Order of enum Cause.
constexpr CauseInfo kCauses[] = {
    /* Fall        */ {false, false, true,  "death.fell.accident.generic"},
    /* Drowning    */ {false, false, true,  "death.attack.drown"},
    /* Lava        */ {false, false, true,  "death.attack.lava"},
    /* Fire        */ {false, false, true,  "death.attack.inFire"},
    /* OnFire      */ {false, false, true,  "death.attack.onFire"},
    /* Void        */ {false, true,  true,  "death.attack.outOfWorld"},
    /* Suffocation */ {false, false, true,  "death.attack.inWall"},
    /* Starvation  */ {false, false, true,  "death.attack.starve"},
    /* Kill        */ {false, true,  false, "death.attack.generic"},
    /* Attack      */ {true,  false, true,  "death.attack.player"},
    /* Arrow       */ {true,  false, true,  "death.attack.arrow"},
    /* Trident     */ {true,  false, true,  "death.attack.trident"},
    /* MobAttack   */ {true,  false, true,  "death.attack.mob"},
    /* Explosion   */ {true,  false, true,  "death.attack.explosion.player"},
    /* Magic       */ {false, false, true,  "death.attack.magic"},
    /* Wither      */ {false, false, true,  "death.attack.wither"},
    /* Thorns      */ {false, false, true,  "death.attack.generic"},
};

const CauseInfo& info(Cause c) { return kCauses[size_t(c)]; }

bool survivalLike(int32_t mode) { return mode == gm::Survival || mode == gm::Adventure; }

void logOnce(const string& what) {
    static set<string> done;
    if (done.size() < 100 && done.insert(what).second) cout << "[Survival] " << what << "\n";
}

// ------------------------------------------------------------------ tables
struct Material { const char* name; int helmet, chest, legs, boots; float toughness; };
constexpr Material kMaterials[] = {
    {"leather", 1, 3, 2, 1, 0}, {"golden", 2, 5, 3, 1, 0}, {"chainmail", 2, 5, 4, 1, 0},
    {"iron", 2, 6, 5, 2, 0},    {"diamond", 3, 8, 6, 3, 2}, {"netherite", 3, 8, 6, 3, 3},
};

// Armor points of one worn item; false if it is not an armor piece this table knows.
bool armorPiece(const string& name, float& points, float& toughness) {
    string n = name.compare(0, 10, "minecraft:") == 0 ? name.substr(10) : name;
    if (n == "turtle_helmet") { points = 2; toughness = 0; return true; }
    for (const Material& m : kMaterials) {
        const string prefix = string(m.name) + "_";
        if (n.compare(0, prefix.size(), prefix) != 0) continue;
        const string kind = n.substr(prefix.size());
        points = kind == "helmet" ? float(m.helmet) : kind == "chestplate" ? float(m.chest)
               : kind == "leggings" ? float(m.legs) : kind == "boots" ? float(m.boots) : -1.0f;
        toughness = m.toughness;
        return points >= 0;
    }
    return false;
}

struct Food_ { const char* name; int nutrition; float saturation; const char* leftover; };
constexpr Food_ kFoods[] = {
    {"apple", 4, 2.4f, nullptr}, {"baked_potato", 5, 6.0f, nullptr}, {"beef", 3, 1.8f, nullptr},
    {"beetroot", 1, 1.2f, nullptr}, {"beetroot_soup", 6, 7.2f, "bowl"}, {"bread", 5, 6.0f, nullptr},
    {"carrot", 3, 3.6f, nullptr}, {"chicken", 2, 1.2f, nullptr}, {"cod", 2, 0.4f, nullptr},
    {"cooked_beef", 8, 12.8f, nullptr}, {"cooked_chicken", 6, 7.2f, nullptr}, {"cooked_cod", 5, 6.0f, nullptr},
    {"cooked_mutton", 6, 9.6f, nullptr}, {"cooked_porkchop", 8, 12.8f, nullptr}, {"cooked_rabbit", 5, 6.0f, nullptr},
    {"cooked_salmon", 6, 9.6f, nullptr}, {"cookie", 2, 0.4f, nullptr}, {"dried_kelp", 1, 0.6f, nullptr},
    {"glow_berries", 2, 0.4f, nullptr}, {"honey_bottle", 6, 1.2f, "glass_bottle"}, {"melon_slice", 2, 1.2f, nullptr},
    {"mushroom_stew", 6, 7.2f, "bowl"}, {"mutton", 2, 1.2f, nullptr}, {"poisonous_potato", 2, 1.2f, nullptr},
    {"porkchop", 3, 1.8f, nullptr}, {"potato", 1, 0.6f, nullptr}, {"pufferfish", 1, 0.2f, nullptr},
    {"pumpkin_pie", 8, 4.8f, nullptr}, {"rabbit", 3, 1.8f, nullptr}, {"rabbit_stew", 10, 12.0f, "bowl"},
    {"rotten_flesh", 4, 0.8f, nullptr}, {"salmon", 2, 0.4f, nullptr}, {"spider_eye", 2, 3.2f, nullptr},
    {"suspicious_stew", 6, 7.2f, "bowl"}, {"sweet_berries", 2, 0.4f, nullptr}, {"tropical_fish", 1, 0.2f, nullptr},
    {"golden_apple", 4, 9.6f, nullptr}, {"enchanted_golden_apple", 4, 9.6f, nullptr},
    {"golden_carrot", 6, 14.4f, nullptr}, {"chorus_fruit", 4, 2.4f, nullptr},
};

// ------------------------------------------------------------------ armor enchantments
constexpr int kProtection = 0, kFireProtection = 1, kFeatherFalling = 2, kBlastProtection = 3, kProjectileProtection = 4,
              kThorns = 5, kRespiration = 6, kSharpness = 9, kFireAspect = 13, kVanishing = 28, kImpaling = 29,
              kDensity = 39, kBreach = 40;

// Protection points of everything worn against this cause; each is 4% less damage, at most 80%.
int protectionPoints(const ClientState& s, Cause c) {
    if (c == Cause::Void || c == Cause::Kill || c == Cause::Starvation) return 0;
    const bool fire = c == Cause::Fire || c == Cause::OnFire || c == Cause::Lava;
    int points = 0;
    for (const auto& a : s.armorItems) {
        points += toolrules::enchantLevel(a, kProtection);
        if (fire) points += 2 * toolrules::enchantLevel(a, kFireProtection);
        if (c == Cause::Explosion) points += 2 * toolrules::enchantLevel(a, kBlastProtection);
        if (c == Cause::Arrow || c == Cause::Trident) points += 2 * toolrules::enchantLevel(a, kProjectileProtection);
        if (c == Cause::Fall) points += 3 * toolrules::enchantLevel(a, kFeatherFalling);
    }
    return min(points, 20);
}

// ------------------------------------------------------------------ world look-ups
string blockAt(int32_t x, int32_t y, int32_t z) { return trueBlockAt(x, y, z); }
int cell(float v) { return int(floorf(v)); }

bool fluidAround(float x, float y, float z, liquid::Kind kind) {
    const liquid::Cell c = liquid::cellAt(cell(x), cell(y), cell(z));
    if (c.fluid.kind != kind) return false;
    // A partly filled cell reaches only part of the way up.
    const float height = (c.fluid.falling || c.fluid.amount >= 8) ? 1.0f : float(c.fluid.amount) / 8.0f;
    return y - floorf(y) < height;
}

bool contains(const string& s, const char* part) { return s.find(part) != string::npos; }

bool climbable(const string& n) { return contains(n, "ladder") || contains(n, "vine") || contains(n, "scaffolding"); }
bool slowsFall(const string& n) { return n == "minecraft:web" || n == "minecraft:cobweb" || contains(n, "sweet_berry_bush") || contains(n, "powder_snow"); }

// A full block around the player's eyes suffocates, unless it is one of the transparent ones.
bool suffocatesAt(float x, float y, float z) {
    const int bx = cell(x), by = cell(y), bz = cell(z);
    const string n = blockAt(bx, by, bz);
    if (n == "minecraft:air") return false;
    // Transparent blocks, and blocks that are not a whole cube (the collision table cannot always tell).
    static const char* kHarmless[] = {"glass", "leaves", "ice", "slime", "honey", "beacon", "spawner", "barrier",
                                      "light_block", "structure_void", "portal", "bubble_column", "slab", "stairs", "fence",
                                      "wall", "trapdoor", "door", "carpet", "layer", "pane", "bars", "chain", "lantern", "torch",
                                      "button", "lever", "pressure_plate", "rail", "sign", "banner", "head", "skull", "_bed",
                                      "cake", "anvil", "cauldron", "hopper", "flower_pot", "frame", "campfire", "candle",
                                      "sapling", "vine", "ladder", "scaffolding", "web", "end_rod", "lightning_rod", "chest",
                                      "enchanting_table", "brewing_stand", "grindstone", "bell", "lectern", "azalea", "dripleaf",
                                      "amethyst_cluster", "bud", "pointed_dripstone", "turtle_egg", "sea_pickle", "coral_fan"};
    for (const char* h : kHarmless) if (contains(n, h)) return false;
    return blockCollisionTop(n, trueBlockHashAt(bx, by, bz)) >= 1.0f;
}

// ------------------------------------------------------------------ packets
void sendEntityEvent(ClientState& to, int64_t runtimeId, uint8_t event) {
    vector<uint8_t> p;
    writeVarInt(p, 27);                       // EntityEvent
    writeVarInt64(p, uint64_t(runtimeId));
    writeUByte(p, event);
    writeZigZag32(p, 0);                      // data
    writeUByte(p, 0);                         // optional "fire at position" (added in newer protocols): not present
    queueGamePacket(to, p);
}

constexpr uint8_t kEventHurt = 2, kEventDeath = 3;

// The event for the player itself (runtime id 1 in its own eyes) and for the others who can see it.
void broadcastEntityEvent(ClientState& who, uint8_t event) {
    sendEntityEvent(who, 1, event);
    flushGamePackets(serverSocket, who.addr, who);
    DimensionScope scope(who.dimension);
    forEachViewer([&](ClientState& c) {
        if (&c == &who || !c.spawned) return;
        sendEntityEvent(c, who.entityId, event);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void sendDeathMessage(const ClientState& victim, Cause cause, const ClientState* by) {
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        vector<uint8_t> p;
        writeVarInt(p, 9);                    // Text
        writeBool(p, true);                   // needs translation
        writeUByte(p, 2);                     // category: message with parameters
        writeUByte(p, 2);                     // type: translation
        const bool shot = cause == Cause::Arrow || cause == Cause::Trident;     // these keys name the shooter
        const bool mob = !g_mobKiller.empty();
        writeString(p, shot && !by && !mob ? "death.attack.generic" : info(cause).deathKey);
        const bool two = ((cause == Cause::Attack || shot) && by) || mob;
        writeVarInt(p, two ? 2 : 1);
        writeString(p, victim.displayName);
        if (two) {
            const string bare = g_mobKiller.rfind("minecraft:", 0) == 0 ? g_mobKiller.substr(10) : g_mobKiller;
            writeString(p, mob ? "%entity." + bare + ".name" : by->displayName);
        }
        writeBool(p, false);                  // queue?
        writeString(p, "");                   // xuid
        writeString(p, "");                   // platform chat id
        writeBool(p, false);                  // no filtered message
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void refreshMetadata(ClientState& s) {
    s.vit.sentOnFire = s.vit.fireTicks > 0;
    sendSetEntityData(serverSocket, s.addr, s);
    flushGamePackets(serverSocket, s.addr, s);
    broadcastPoseIfChanged(s);
}

// ------------------------------------------------------------------ knockback
// SetActorMotion to the victim itself: its client moves it, and the others see the positions it then reports.
void knockBack(ClientState& victim, const ClientState& attacker, int extraLevels) {
    float dx = victim.posX - attacker.posX, dz = victim.posZ - attacker.posZ;
    float len = sqrtf(dx * dx + dz * dz);
    if (len < 0.01f) {                                   // standing inside each other: away from where the attacker looks
        const float yaw = attacker.yaw * 3.14159265f / 180.0f;
        dx = -sinf(yaw); dz = cosf(yaw); len = 1.0f;
    }
    knockBackAlong(victim, dx / len, dz / len, 0.4f + 0.3f * float(min(extraLevels, 5)));
}

// ------------------------------------------------------------------ death
void dropAll(ClientState& v) {
    const float x = v.posX, y = v.posY - kEyeHeight + 0.4f, z = v.posZ;
    int dropped = 0;
    auto drop = [&](ClientState::ItemStackSlot& slot) {
        if (slot.count == 0 || slot.name.empty() || toolrules::enchantLevel(slot, kVanishing) > 0) { slot = ClientState::ItemStackSlot(); return; }
        const float angle = float(rand() % 628) / 100.0f, speed = 0.08f + float(rand() % 10) / 100.0f;
        spawnDroppedItem(slot, x, y, z, cosf(angle) * speed, 0.2f, sinf(angle) * speed, 1000);
        slot = ClientState::ItemStackSlot();
        dropped++;
    };
    for (auto& s : v.mainInventory) drop(s);
    for (auto& s : v.armorItems) drop(s);
    drop(v.offhandItem);
    drop(v.cursorItem);
    v.pendingCreatedOutput = ClientState::ItemStackSlot();
    if (dropped) cout << "[Survival] " << v.displayName << " dropped " << dropped << " stacks\n";
}

void die(ClientState& v, Cause cause, ClientState* by) {
    ClientState::Vitals& t = v.vit;
    t.dead = true;
    crafting::returnItems(v, false);     // grid, uncollected result and cursor back into the inventory (dropped below)
    t.health = 0;
    t.fireTicks = 0;
    t.fallDistance = 0;
    t.hurtTicks = 0;
    v.isBreakingBlock = false;
    rangedUse::cancelDraw(v);
    cout << "[Survival] " << v.displayName << " died (" << info(cause).deathKey << ")\n";
    effects::clear(v);
    sendVitals(v, true);
    broadcastEntityEvent(v, kEventDeath);        // the death animation; for the player itself the death screen
    sendDeathMessage(v, cause, by);
    experience::onDeath(v, getConfig().keepInventory);     // level x 7 points (at most 100) drop as orbs; the level starts again at 0
    if (!getConfig().keepInventory) {
        dropAll(v);
        resyncInventory(v);
        sendInventoryContent(serverSocket, v.addr, v, InventoryWindowId::Armor);
        sendInventoryContent(serverSocket, v.addr, v, InventoryWindowId::OffHand);
        flushGamePackets(serverSocket, v.addr, v);
    }
    refreshMetadata(v);
}

// ------------------------------------------------------------------ one tick of one player
void exhaust(ClientState& s, float amount) { s.vit.exhaustion = fminf(s.vit.exhaustion + amount, 40.0f); }

void tickHunger(ClientState& s) {
    ClientState::Vitals& v = s.vit;
    while (v.exhaustion >= 4.0f) {
        v.exhaustion -= 4.0f;
        if (v.saturation > 0) v.saturation = fmaxf(0.0f, v.saturation - 1.0f);
        else if (v.food > 0) v.food--;
    }
    if (v.saturation > float(v.food)) v.saturation = float(v.food);

    if (v.food >= 20 && v.saturation > 0 && v.health < v.maxHealth) {         // fast healing
        if (++v.regenTimer >= 10) {
            const float spend = fminf(v.saturation, 6.0f);
            heal(s, spend / 6.0f);
            exhaust(s, spend);
            v.regenTimer = 0;
        }
    } else if (v.food >= 18 && v.health < v.maxHealth) {                      // slow healing
        if (++v.regenTimer >= 80) { heal(s, 1.0f); exhaust(s, 6.0f); v.regenTimer = 0; }
    } else if (v.food <= 0) {                                                 // starving
        if (++v.regenTimer >= 80) {
            v.regenTimer = 0;
            const int level = difficulty();
            const float floorHp = level >= 3 ? 0.0f : level == 2 ? 1.0f : 10.0f;
            if (v.health > floorHp) hurt(s, Cause::Starvation, 1.0f);
        }
    } else {
        v.regenTimer = 0;
    }
}

void tickEnvironment(ClientState& s) {
    ClientState::Vitals& v = s.vit;
    const float x = s.posX, z = s.posZ, eye = s.posY, feet = s.posY - kEyeHeight;

    const bool lava = fluidAround(x, feet, z, liquid::Kind::Lava) || fluidAround(x, feet + 0.9f, z, liquid::Kind::Lava);
    const bool water = fluidAround(x, feet, z, liquid::Kind::Water) || fluidAround(x, feet + 0.9f, z, liquid::Kind::Water);
    const string atFeet = blockAt(cell(x), cell(feet), cell(z));
    const bool fire = atFeet == "minecraft:fire" || atFeet == "minecraft:soul_fire";

    // Burning: lava and fire set the player alight, water puts it out.
    if (water) v.fireTicks = 0;
    if (lava) { hurt(s, Cause::Lava, 4.0f); v.fireTicks = 300; }
    if (fire) { hurt(s, Cause::Fire, atFeet == "minecraft:soul_fire" ? 2.0f : 1.0f); if (v.fireTicks < 160) v.fireTicks = 160; }
    if (v.fireTicks > 0) {
        v.fireTicks--;
        if (v.fireTicks % 20 == 0) hurt(s, Cause::OnFire, 1.0f);
    }
    if ((v.fireTicks > 0) != v.sentOnFire) refreshMetadata(s);

    // Breathing.
    if (fluidAround(x, eye, z, liquid::Kind::Water) && !effects::level(s, effects::WaterBreathing) &&
        !effects::level(s, effects::ConduitPower)) {
        const int breath = toolrules::enchantLevel(s.armorItems[0], kRespiration);
        if (breath > 0 && rand() % (breath + 1) != 0) {}
        else if (--v.airSupply <= -20) { v.airSupply = 0; hurt(s, Cause::Drowning, 2.0f); }
    } else if (v.airSupply < kMaxAir) {
        v.airSupply = min(kMaxAir, v.airSupply + 4);
    }
    if (v.airSupply != v.sentAir && (v.airSupply >= kMaxAir || v.airSupply <= 0 || abs(v.airSupply - v.sentAir) >= 5)) {
        v.sentAir = v.airSupply;
        refreshMetadata(s);
    }

    if (suffocatesAt(x, eye, z)) hurt(s, Cause::Suffocation, 1.0f);
}

void tickPlayer(ClientState& s) {
    ClientState::Vitals& v = s.vit;
    if (!s.spawned || v.dead) return;
    DimensionScope scope(s.dimension);
    if (v.hurtTicks > 0) v.hurtTicks--;
    if (v.graceTicks > 0) v.graceTicks--;
    effects::tick(s);                                 // durations run in every game mode
    if (v.dead) return;

    if (!canTakeDamage(s)) {                          // creative, spectator, or damage switched off: nothing to lose
        v.fireTicks = 0;
        v.airSupply = kMaxAir;
        v.fallDistance = 0;
        if (v.sentOnFire || v.sentAir != kMaxAir) { v.sentAir = kMaxAir; refreshMetadata(s); }
        return;
    }
    tickEnvironment(s);
    if (v.dead) return;
    tickHunger(s);
    sendVitals(s);
}

}  // namespace

// ============================================================ public
bool damageEnabled() { return getConfig().damage; }
bool pvpEnabled() { return getConfig().pvp && getConfig().damage; }

bool canTakeDamage(const ClientState& s) {
    return damageEnabled() && s.spawned && !s.vit.dead && survivalLike(s.gameMode);
}

float armorDefense(const ClientState& s, float* toughness) {
    float points = 0, tough = 0;
    for (const auto& item : s.armorItems) {
        if (item.count == 0 || item.name.empty()) continue;
        float p = 0, t = 0;
        if (armorPiece(item.name, p, t)) { points += p; tough += t; }
        else if (item.name.find("elytra") == string::npos) logOnce("armor item " + item.name + " gives no protection (not in the table)");
    }
    if (toughness) *toughness = tough;
    return fminf(points, 20.0f);
}

float reduceForArmor(float damage, float defense, float toughness) {
    if (damage <= 0 || defense <= 0) return damage;
    const float effective = fminf(20.0f, fmaxf(defense / 5.0f, defense - damage / (2.0f + toughness / 4.0f)));
    return damage * (1.0f - effective / 25.0f);
}

float weaponDamage(const string& itemName) { return toolrules::attackDamage(itemName); }

bool foodValue(const string& itemName, Food& out) {
    const string n = itemName.compare(0, 10, "minecraft:") == 0 ? itemName.substr(10) : itemName;
    for (const Food_& f : kFoods) {
        if (n != f.name) continue;
        out.nutrition = f.nutrition;
        out.saturation = f.saturation;
        out.leftover = f.leftover;
        out.alwaysEdible = n == "golden_apple" || n == "enchanted_golden_apple" || n == "chorus_fruit" || n == "suspicious_stew";
        return true;
    }
    return false;
}

void sendVitals(ClientState& s, bool force) {
    ClientState::Vitals& v = s.vit;
    const bool healthChanged = force || fabsf(v.health - v.sentHealth) > 0.001f;
    const bool foodChanged = force || v.food != v.sentFood || fabsf(v.saturation - v.sentSaturation) >= 0.5f;
    if (healthChanged) {
        sendUpdateAttributesHealth(serverSocket, s.addr, s, v.health, v.maxHealth, s.absorption);
        v.sentHealth = v.health;
    }
    if (foodChanged) {
        sendUpdateAttributesFood(serverSocket, s.addr, s, v.food, v.saturation, v.exhaustion);
        v.sentFood = v.food;
        v.sentSaturation = v.saturation;
    }
    if (healthChanged || foodChanged) flushGamePackets(serverSocket, s.addr, s);
    if (force) experience::sync(s, true);       // respawn, dimension change: the level bar is sent again with health and food
}

void heal(ClientState& s, float amount) {
    ClientState::Vitals& v = s.vit;
    if (v.dead || amount <= 0) return;
    v.health = fminf(v.maxHealth, v.health + amount);
}

void knockBackAlong(ClientState& victim, float dirX, float dirZ, float horizontalStrength) {
    const float len = sqrtf(dirX * dirX + dirZ * dirZ);
    const float ux = len > 1e-6f ? dirX / len : 0.0f, uz = len > 1e-6f ? dirZ / len : 0.0f;
    float resist = 0;
    for (const auto& a : victim.armorItems)
        if (a.count && a.name.compare(0, 20, "minecraft:netherite_") == 0) resist += 0.1f;
    const float keep = fmaxf(0.0f, 1.0f - resist);
    const float horizontal = horizontalStrength * keep;
    vector<uint8_t> p;
    writeVarInt(p, 40);                                  // SetActorMotion
    writeVarInt64(p, 1);                                 // the victim's own view of itself
    writeFloat(p, ux * horizontal);
    writeFloat(p, 0.4f * keep);
    writeFloat(p, uz * horizontal);
    writeVarInt64(p, 0);                                 // tick
    queueGamePacket(victim, p);
    flushGamePackets(serverSocket, victim.addr, victim);
}

void ignite(ClientState& s, int ticks) {
    if (canTakeDamage(s) && s.vit.fireTicks < ticks) s.vit.fireTicks = ticks;
}

void hurtAnimation(ClientState& s) { broadcastEntityEvent(s, kEventHurt); }

void fullHeal(ClientState& s) {
    s.vit.health = s.vit.maxHealth;
    sendVitals(s);
}

float hurt(ClientState& victim, Cause cause, float amount, ClientState* attacker) {
    ClientState::Vitals& v = victim.vit;
    const CauseInfo& ci = info(cause);
    if (!victim.spawned || v.dead || amount <= 0) return 0;
    if (cause == Cause::Kill) {
        die(victim, cause, attacker);
        return v.maxHealth;
    }
    if (ci.survivalOnly && !canTakeDamage(victim)) return 0;
    if ((cause == Cause::Fire || cause == Cause::OnFire || cause == Cause::Lava) && effects::level(victim, effects::FireResistance)) return 0;
    if (!ci.bypassesFrames) {
        if (v.graceTicks > 0) return 0;
        if (v.hurtTicks > 0) {                         // vanilla: only a stronger hit during the frames counts, by the difference
            if (amount <= v.lastDamage) return 0;
            const float extra = amount - v.lastDamage;
            v.lastDamage = amount;
            amount = extra;
        } else {
            v.lastDamage = amount;
            v.hurtTicks = kHurtFrames;
        }
    }
    if (ci.armor) {
        float tough = 0;
        const float defense = armorDefense(victim, &tough);
        const float after = reduceForArmor(amount, defense, tough);
        float kept = amount > 0 ? after / amount : 1.0f;
        if (cause == Cause::Attack && attacker)          // Breach weakens the armor of whoever a mace hits
            kept = fminf(1.0f, kept + 0.15f * float(toolrules::enchantLevel(
                                              attacker->mainInventory[attacker->selectedHotbarSlot < 9 ? attacker->selectedHotbarSlot : 0], kBreach)));
        amount *= kept;
    }
    if (cause != Cause::Void)
        amount *= fmaxf(0.0f, 1.0f - 0.2f * float(effects::level(victim, effects::Resistance)));
    amount *= 1.0f - 0.04f * float(protectionPoints(victim, cause));
    const float soaked = fminf(amount, victim.absorption);       // absorption hearts go first
    amount = fminf(amount - soaked, v.health);
    victim.absorption -= soaked;
    if (soaked > 0) v.sentHealth = -1.0f;
    v.health -= amount;
    amount += soaked;
    // Thorns: the one who hit may be hurt back (the Thorns cause itself never does this).
    if (attacker && attacker != &victim && (cause == Cause::Attack || cause == Cause::Arrow || cause == Cause::Trident))
        for (const auto& a : victim.armorItems) {
            const int thorns = toolrules::enchantLevel(a, kThorns);
            if (thorns > 0 && rand() % 100 < 15 * thorns) { hurt(*attacker, Cause::Thorns, float(1 + rand() % 4)); break; }
        }
    exhaust(victim, 0.1f);
    cout << "[Survival] " << victim.displayName << " took " << amount << " damage (" << info(cause).deathKey << "), health "
         << v.health << "\n";
    broadcastEntityEvent(victim, kEventHurt);
    if (v.health <= 0.0f) {
        die(victim, cause, attacker);
    } else {
        sendVitals(victim);
    }
    return amount;
}

float hurtByMob(ClientState& victim, Cause cause, float amount, const std::string& mobType) {
    g_mobKiller = mobType;
    const float done = hurt(victim, cause, amount);
    g_mobKiller.clear();
    return done;
}

int difficulty() {
    const int configured = getConfig().difficulty;
    if (configured >= 0) return configured;
    int64_t saved = 0;
    if (importedWorldActive() && importedLevelInt("Difficulty", saved) && saved >= 0 && saved <= 3) return int(saved);
    return 2;
}

void kill(ClientState& victim, ClientState* by) { hurt(victim, Cause::Kill, 1000.0f, by); }

void tickOnce() {
    forEachClient([](ClientState& c) { tickPlayer(c); });
}

void tick() { tickOnce(); }     // ONE game tick (the tick system calls this 20 times a second)

void onMove(ClientState& s) {
    ClientState::Vitals& v = s.vit;
    const float x = s.posX, y = s.posY, z = s.posZ;
    if (!s.spawned || v.dead) { v.havePrev = false; return; }
    if (!v.havePrev) { v.havePrev = true; v.prevX = x; v.prevY = y; v.prevZ = z; v.prevDy = 0; v.fallDistance = 0; return; }
    const float dx = x - v.prevX, dy = y - v.prevY, dz = z - v.prevZ;
    const float horizontal = sqrtf(dx * dx + dz * dz);
    const float prevDy = v.prevDy;
    v.prevX = x; v.prevY = y; v.prevZ = z; v.prevDy = dy;
    if (horizontal > 12.0f || fabsf(dy) > 12.0f) { v.fallDistance = 0; return; }   // a teleport, not a fall

    if (!canTakeDamage(s)) { v.fallDistance = 0; return; }
    if (s.isSprinting && horizontal > 0.0f) exhaust(s, 0.1f * horizontal);

    DimensionScope scope(s.dimension);
    const float feet = y - kEyeHeight;
    const string inside = blockAt(cell(x), cell(feet + 0.1f), cell(z));
    const bool wet = fluidAround(x, feet + 0.1f, z, liquid::Kind::Water) || fluidAround(x, feet + 0.1f, z, liquid::Kind::Lava);
    if (wet || climbable(inside) || slowsFall(inside) || v.gliding || effects::level(s, effects::SlowFalling) ||
        effects::level(s, effects::Levitation)) { v.fallDistance = 0; return; }

    if (dy < 0) v.fallDistance += -dy;
    else if (dy > 0) v.fallDistance = fmaxf(0.0f, v.fallDistance - dy);

    const bool landed = prevDy < -0.02f && dy > -0.005f;
    if (landed) {
        const float distance = v.fallDistance;
        v.fallDistance = 0;
        const float safe = 3.0f + float(effects::level(s, effects::JumpBoost));
        if (distance > safe) {
            float damage = ceilf(distance - safe);
            const string below = blockAt(cell(x), cell(feet - 0.2f), cell(z));
            if (below == "minecraft:slime_block") damage = 0;
            else if (below == "minecraft:hay_block" || below == "minecraft:honey_block") damage *= 0.2f;
            else if (below.find("_bed") != string::npos) damage *= 0.5f;
            if (damage >= 1.0f) hurt(s, Cause::Fall, damage);
        }
    }
}

void onJump(ClientState& s) {
    if (canTakeDamage(s)) exhaust(s, s.isSprinting ? 0.2f : 0.05f);
}

void onBlockBreak(ClientState& s) {
    if (canTakeDamage(s)) exhaust(s, 0.005f);
}

void setGliding(ClientState& s, bool gliding) {
    s.vit.gliding = gliding;
    if (gliding) s.vit.fallDistance = 0;
}

void onTeleport(ClientState& s) {
    s.vit.fallDistance = 0;
    s.vit.havePrev = false;
    s.vit.graceTicks = kJoinGraceTicks;
    s.vit.gliding = false;
}

bool handleAttack(ClientState& attacker, uint64_t targetEntityId) {
    ClientState* victim = nullptr;
    forEachClient([&](ClientState& c) { if (c.entityId != 0 && uint64_t(c.entityId) == targetEntityId && &c != &attacker) victim = &c; });
    if (!victim) return false;                                   // not a player: the caller decides
    if (!attacker.spawned || attacker.vit.dead || !victim->spawned || victim->vit.dead) return true;
    if (attacker.gameMode == gm::Spectator || victim->dimension != attacker.dimension) return true;
    if (!pvpEnabled()) return true;
    const float dx = victim->posX - attacker.posX, dz = victim->posZ - attacker.posZ;
    const float dy = (victim->posY - kEyeHeight + 0.9f) - attacker.posY;
    if (dx * dx + dy * dy + dz * dz > kReach * kReach) return true;

    const ClientState::ItemStackSlot held = attacker.mainInventory[attacker.selectedHotbarSlot < 9 ? attacker.selectedHotbarSlot : 0];
    float damage = effects::meleeDamage(attacker.effects, held.count ? weaponDamage(held.name) : 1.0f);
    damage += 1.25f * float(toolrules::enchantLevel(held, kSharpness));
    if (toolrules::enchantLevel(held, kImpaling) > 0 && isWet(*victim)) damage += 2.5f * float(toolrules::enchantLevel(held, kImpaling));
    if (attacker.vit.fallDistance > 0.0f) {
        damage *= 1.5f;                                                                // a hit while falling is critical
        damage += 0.5f * float(toolrules::enchantLevel(held, kDensity)) * attacker.vit.fallDistance;
    }
    // Bedrock has no attack cooldown. What limits hits is the victim's half second of invulnerability (hurt()):
    // only a hit that lands wears the weapon, and only a fresh one (not a stronger follow-up) knocks back.
    const bool fresh = victim->vit.hurtTicks == 0;
    if (hurt(*victim, Cause::Attack, damage, &attacker) <= 0) return true;
    exhaust(attacker, 0.1f);
    if (const int flames = toolrules::enchantLevel(held, kFireAspect)) ignite(*victim, 80 * flames);
    if (fresh && !victim->vit.dead)
        knockBack(*victim, attacker, toolrules::enchantLevel(held, toolrules::kKnockback) + (attacker.isSprinting ? 1 : 0));
    if (held.count) tooluse::wearHeld(attacker, toolrules::attackWear(held.name));
    return true;
}

bool handleConsume(ClientState& s) {
    ClientState::ItemStackSlot& held = s.mainInventory[s.selectedHotbarSlot < 36 ? s.selectedHotbarSlot : 0];
    Food f;
    if (s.vit.dead || held.count == 0) return false;
    if (held.name == "minecraft:potion" || held.name == "minecraft:milk_bucket") {
        const string name = held.name;
        const uint32_t aux = held.aux;
        if (s.gameMode != gm::Creative) {             // the empty container takes its place
            ResolvedItem empty;
            held = ClientState::ItemStackSlot();
            if (resolveItemName(name == "minecraft:potion" ? "glass_bottle" : "bucket", 0, empty)) {
                held.name = empty.name; held.aux = empty.aux; held.blockRuntimeId = empty.blockRuntimeId;
                held.count = 1; held.stackNetworkId = s.nextStackNetworkId++;
            }
        }
        if (name == "minecraft:potion") effects::applyPotion(s, &s, aux, 1.0f, 1.0f);
        else effects::consumed(s, name);
        resyncInventory(s);
        return true;
    }
    if (!foodValue(held.name, f)) return false;
    if (s.vit.food >= 20 && !f.alwaysEdible) { resyncInventory(s); return true; }   // the client was wrong: give the item back
    const string eaten = held.name;
    s.vit.food = min(20, s.vit.food + f.nutrition);
    s.vit.saturation = fminf(float(s.vit.food), s.vit.saturation + f.saturation);
    if (s.gameMode != gm::Creative) {
        held.count--;
        if (held.count == 0) held = ClientState::ItemStackSlot();
        else held.stackNetworkId = s.nextStackNetworkId++;
        if (f.leftover) {
            ResolvedItem item;
            if (resolveItemName(f.leftover, 0, item)) addItemToInventory(s, item, 1);
        }
    }
    effects::consumed(s, eaten);
    resyncInventory(s);
    sendVitals(s);
    return true;
}

bool isWet(const ClientState& s) {
    DimensionScope scope(s.dimension);
    const float feet = s.posY - kEyeHeight;
    return fluidAround(s.posX, feet + 0.1f, s.posZ, liquid::Kind::Water) || (s.dimension == kOverworld && weather::raining());
}

void revive(ClientState& s) {
    s.absorption = 0;
    s.effectsSynced = false;
    const bool wasDead = s.vit.dead;
    s.vit = ClientState::Vitals();
    s.vit.graceTicks = kJoinGraceTicks;
    sendVitals(s, true);
    refreshMetadata(s);
    if (wasDead) cout << "[Survival] " << s.displayName << " respawned\n";
}

}  // namespace survival
