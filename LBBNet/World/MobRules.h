#pragma once
// What mobs drop, where they appear naturally and when they leave. No networking and no globals apart from the mob
// list (Mobs.h): blocks, biomes and light are asked for through SpawnWorld, so it can be tested on any terrain.
#include "MobPhysics.h"
#include <random>

namespace mobs {

struct Drop { std::string item; int count; };

// Vanilla loot of the supported mobs. Looting adds up to one per level to each entry's maximum; a mob that dies
// burning drops cooked meat. A type without a table drops nothing.
std::vector<Drop> lootFor(const std::string& type, int looting, bool burning, std::mt19937& rng);
// Experience for a mob a player killed (farm animals: 1-3).
int experienceFor(const std::string& type, std::mt19937& rng);

struct SpawnWorld {
    MobWorld w;
    std::function<std::string(int32_t, int32_t, int32_t)> block;
    std::function<int(int32_t, int32_t, int32_t)> biome;     // legacy biome id, -1 unknown
    std::function<int32_t(int32_t, int32_t)> scanTop;        // nothing is above this height in the column
    int32_t dayTime = 6000;
};

// The farm animals that belong to a biome (vanilla); empty for deserts, oceans, the Nether, unknown ids...
std::vector<std::string> typesFor(int biome);

// Light 0..15 at a cell, approximated: the sky straight above (no sideways spread) dimmed at night, and light blocks
// close by (walls between are ignored).
int lightAt(const SpawnWorld& world, int32_t x, int32_t y, int32_t z);

// Whether a mob of this type may appear naturally with its feet on top of the block at (x, groundY, z).
bool canSpawnOn(const SpawnWorld& world, const std::string& type, int32_t x, int32_t groundY, int32_t z);

struct SpawnRules { int dimension = 0; int cap = 16; int maxMobs = 50; int attempts = 12; };
struct PlayerSpot { float x, z; };
// One spawning round around the players of a dimension. held(cx, cz): a player has that chunk. Returns how many
// appeared.
int naturalSpawn(const SpawnWorld& world, const std::vector<PlayerSpot>& players,
                 const std::function<bool(int32_t, int32_t)>& held, const SpawnRules& rules, std::mt19937& rng);

// Called once a second per naturally spawned mob. nearest: horizontal distance to the closest player in its
// dimension, -1 when there is none. True: remove it.
bool shouldDespawn(Mob& m, float nearest, bool held, int distance, std::mt19937& rng);

}  // namespace mobs
