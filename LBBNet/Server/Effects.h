#pragma once
// ---------------------------------------------------------------------------
// Status effects (Bedrock ids), potions, splash and lingering potions, and what food and drink do.
// Players and mobs keep a list of StatusEffect; this module adds, ticks, removes and announces them.
// Rules that change damage live in Survival.cpp and ask level(). docs/EFFECTS.md.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>
#include "StatusEffect.h"
#include "../../LBNet/Server/Clients.h"

namespace effects {

enum Id {
    Speed = 1, Slowness, Haste, MiningFatigue, Strength, InstantHealth, InstantDamage, JumpBoost, Nausea, Regeneration,
    Resistance, FireResistance, WaterBreathing, Invisibility, Blindness, NightVision, Hunger, Weakness, Poison, Wither,
    HealthBoost, Absorption, Saturation, Levitation, FatalPoison, ConduitPower, SlowFalling, BadOmen, VillageHero,
    Darkness, TrialOmen, WindCharged, Weaving, Oozing, Infested, RaidOmen, BreathOfTheNautilus, Last = BreathOfTheNautilus
};

const char* name(int id);                       // "speed"; "" for an unknown id
int idByName(const std::string& text);          // name or number, with or without "minecraft:"; 0: unknown
bool instant(int id);
bool harmful(int id);
// What a potion with this data value gives, at drinking strength. Empty: water, mundane, ... or unknown.
std::vector<StatusEffect> potionEffects(uint32_t aux);

int level(const ClientState& s, int id);        // 0: not active, else amplifier + 1
int level(const std::vector<StatusEffect>& list, int id);
// Adds or upgrades (a weaker or shorter one never replaces a stronger one). Instant effects act at once;
// instantScale scales them (splash distance).
void add(ClientState& s, int id, int amp, int ticks, bool particles = true, ClientState* source = nullptr, float instantScale = 1.0f);
bool remove(ClientState& s, int id);
void clear(ClientState& s);

// May `source` (nullptr: nobody) put this effect on `target`? Harmful ones from another player need pvp= and a
// target that can take damage.
bool allowedOn(const ClientState& target, const ClientState* source, int id);
// Every effect of a potion, durations x durationScale.
void applyPotion(ClientState& target, ClientState* source, uint32_t aux, float durationScale, float instantScale);

void consumed(ClientState& s, const std::string& itemName);   // food side effects, milk, honey, golden apples

// A splash potion breaking / a lingering potion leaving its cloud.
void splash(int dimension, float x, float y, float z, uint32_t aux, int64_t ownerEntityId, ClientState* direct);
void cloud(int dimension, float x, float y, float z, uint32_t aux, int64_t ownerEntityId);

void tick(ClientState& s);      // one game tick of one living player
void tickWorld();               // one game tick of clouds and of effects on mobs
size_t cloudCount();

float meleeDamage(const std::vector<StatusEffect>& list, float base);   // Strength and Weakness (Bedrock formulas)
float maxHealth(const ClientState& s);

}  // namespace effects
