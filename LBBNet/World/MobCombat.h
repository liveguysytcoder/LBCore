#pragma once
// How hostile mobs behave: who they hunt, how they get there, when they hit, shoot or light their fuse, and whether
// daylight sets them on fire. No networking and no globals: it only changes the Mob and says what should happen, so it
// can be tested on any terrain.
#include "MobPhysics.h"
#include <random>

namespace mobs {

constexpr int kFuseTicks = 30;          // 1.5 s
constexpr float kDetectRange = 16.0f, kForgetRange = 32.0f;

// A player who may be hunted (alive, survival or adventure, damage on); y is the feet.
struct Target { int64_t id; float x, y, z; int dimension; };

struct CombatWorld {
    MobWorld w;                                               // doors shut
    std::function<std::string(int32_t, int32_t, int32_t)> block;
    std::function<int32_t(int32_t, int32_t)> scanTop;         // nothing is above this height in the column
    int difficulty = 2;
    bool day = false;                                         // the sun is up (Overworld only)
    int pathNodes = 400, pathLength = 48;
};

struct Action { bool melee = false, shoot = false, explode = false; int64_t target = 0; };

// Nothing opaque between the two points.
bool canSee(const MobWorld& w, float ax, float ay, float az, float bx, float by, float bz);
// Open sky above the cell (glass lets the sun through, leaves and everything solid do not).
bool skyAbove(const CombatWorld& c, int32_t x, int32_t y, int32_t z);
// Damage of one melee hit on a player, before armor.
float meleeDamage(const std::string& type, int difficulty);

// One tick, before step(). `searches` is the tick's shared path search budget.
Action think(Mob& m, const CombatWorld& c, const std::vector<Target>& targets, int& searches, std::mt19937& rng);

}  // namespace mobs
