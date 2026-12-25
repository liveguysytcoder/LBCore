#pragma once
// ---------------------------------------------------------------------------
// Survival rules: health, damage, armor, hunger, natural healing, death and respawn.
//
//   * Damage comes from falling, drowning, lava, fire, the void, suffocation, starvation, other players and
//     /kill. Each source has a Cause; armor reduces some of them (kCauses in Survival.cpp says which).
//   * Only survival and adventure players take damage. Creative and spectator players never do, except from
//     /kill. `damage=false` in server.properties switches all damage and hunger loss off (lobbies);
//     `pvp=false` stops players hurting each other.
//   * Death: the client is sent health 0 and the death animation (that shows the death screen), the items
//     drop (unless keep-inventory=true), a death message goes to everyone. Pressing "Respawn" brings the
//     player back at the world spawn, in the Overworld, at full health (RespawnPacket.cpp calls revive()).
//   * A player that fell out of the world takes void damage; where no damage applies the old rescue
//     (DimensionChange.h) moves them back to the spawn instead.
//
// Everything runs in game ticks (20 per second). tick() is called from the main loop; tickOnce() is one
// tick, exposed so that tests can step the clock.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include "../../LBNet/Server/Clients.h"

namespace survival {

enum class Cause { Fall, Drowning, Lava, Fire, OnFire, Void, Suffocation, Starvation, Kill, Attack, Arrow, Trident, MobAttack, Explosion, Magic, Wither, Thorns };

bool damageEnabled();   // damage= in server.properties
bool pvpEnabled();      // pvp= (needs damage)

// Alive, spawned, survival or adventure, and damage switched on.
bool canTakeDamage(const ClientState& s);

// Armor points and toughness worn (armor items the game does not know count as 0).
float armorDefense(const ClientState& s, float* toughness = nullptr);
// What is left of `damage` for a player wearing that much armor.
float reduceForArmor(float damage, float defense, float toughness);

// Damage dealt by an item in the hand (1 for a fist or anything that is not a weapon).
float weaponDamage(const std::string& itemName);
// Hunger and saturation an item gives; false if it is not food.
struct Food { int nutrition = 0; float saturation = 0; bool alwaysEdible = false; const char* leftover = nullptr; };
bool foodValue(const std::string& itemName, Food& out);

// Applies damage with armor, invulnerability frames and all. Returns what was taken off (0 if nothing).
// Kill and Void are not stopped by invulnerability frames or the spawn grace period.
float hurt(ClientState& victim, Cause cause, float amount, ClientState* attacker = nullptr);
// Damage done by a mob (melee, its arrow, its explosion): the death message names that mob type.
float hurtByMob(ClientState& victim, Cause cause, float amount, const std::string& mobType);
// 0 peaceful, 1 easy, 2 normal, 3 hard: difficulty= in server.properties, else the map's level.dat, else normal.
int difficulty();
void kill(ClientState& victim, ClientState* by = nullptr);   // /kill: works in any game mode
void heal(ClientState& s, float amount);
// Pushes the victim along (dirX, dirZ) and up by 0.4; netherite armor resists. Used by melee and projectiles.
void knockBackAlong(ClientState& victim, float dirX, float dirZ, float horizontalStrength);
void ignite(ClientState& s, int ticks);             // sets the player alight if it can take damage
void hurtAnimation(ClientState& s);                 // the hurt flash, without any damage
void fullHeal(ClientState& s);

void tick();       // real time -> game ticks
void tickOnce();   // one game tick for every player

// Called from the packet handlers.
void onMove(ClientState& s);                       // after the position was updated: falling, sprint exhaustion
void onJump(ClientState& s);
void onBlockBreak(ClientState& s);
void setGliding(ClientState& s, bool gliding);
void onTeleport(ClientState& s);                   // dimension change / respawn: forget the fall, short grace
bool handleAttack(ClientState& attacker, uint64_t targetEntityId);   // true if the target was a player
bool isWet(const ClientState& s);                  // in water, or in the rain
bool handleConsume(ClientState& s);                // the player finished eating the item in hand
void revive(ClientState& s);                       // the death screen was answered: alive again at full health
void sendVitals(ClientState& s, bool force = false);   // health and hunger to the player, if they changed

}  // namespace survival
