#pragma once
// Numbers and names behind bows, crossbows, tridents and thrown items. Pure functions: no networking, no world.
#include <string>

namespace projrules {

enum class Kind { Arrow, Trident, Snowball, Egg, EnderPearl, XpBottle, SplashPotion, LingeringPotion };

struct Flight {            // physics of one kind
    float gravity;         // subtracted from vy every tick, AFTER moving
    float drag;            // velocity multiplier per tick in air
    float dragWater;       // velocity multiplier per tick when the projectile centre is in water
    float halfSize;        // collision half size used against players (added to the player's box)
};
Flight flightOf(Kind k);

float bowPower(int drawTicks);              // 0 if the draw is too short to shoot
float bowSpeed(float power);                // blocks per tick
bool  bowCrit(float power);                 // power >= 1.0
float arrowBaseDamage(int powerLevel);      // 2.0 + (level ? 0.5*level + 0.5 : 0)
int   arrowHitDamage(float speed, float baseDamage, bool crit, int critRoll);
int   crossbowChargeTicks(int quickCharge); // 25 - 5*level, min 0
float crossbowSpeed();
int   tridentMinDrawTicks();
float tridentSpeed();
float tridentDamage();
struct Throwable { const char* item; Kind kind; float speed; float pitchOffsetDeg; int cooldownTicks; };
const Throwable* throwableFor(const std::string& itemName);   // nullptr if the item is not thrown
int   arrowDespawnTicks();                  // after landing
float punchStrength(int level);             // horizontal knockback of a hit
int   flameTicks();

}  // namespace projrules
