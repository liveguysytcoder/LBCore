#include "ProjectileRules.h"
#include <algorithm>
#include <cmath>

namespace projrules {

Flight flightOf(Kind k) {
    switch (k) {
        case Kind::Arrow:    return {0.05f, 0.99f, 0.60f, 0.25f};
        case Kind::Trident:  return {0.05f, 0.99f, 0.99f, 0.25f};
        case Kind::SplashPotion: case Kind::LingeringPotion: return {0.05f, 0.99f, 0.80f, 0.125f};
        case Kind::XpBottle: return {0.07f, 0.99f, 0.80f, 0.125f};
        default:             return {0.03f, 0.99f, 0.80f, 0.125f};
    }
}

float bowPower(int drawTicks) {
    const float f = float(std::max(0, std::min(drawTicks, 20))) / 20.0f;
    float p = (f * f + f * 2.0f) / 3.0f;
    if (p > 1.0f) p = 1.0f;
    return p < 0.1f ? 0.0f : p;
}
float bowSpeed(float power) { return power * 3.0f; }
bool bowCrit(float power) { return power >= 1.0f; }
float arrowBaseDamage(int powerLevel) { return 2.0f + (powerLevel > 0 ? 0.5f * float(powerLevel) + 0.5f : 0.0f); }

int arrowHitDamage(float speed, float baseDamage, bool crit, int critRoll) {
    int d = int(std::ceil(speed * baseDamage - 1e-4f));     // the margin keeps 3.0000001 x 2 from becoming 7
    if (crit) d += critRoll;
    return std::max(1, d);
}

int crossbowChargeTicks(int quickCharge) { return std::max(0, 25 - 5 * std::max(0, std::min(quickCharge, 5))); }
float crossbowSpeed() { return 3.15f; }
int tridentMinDrawTicks() { return 10; }
float tridentSpeed() { return 2.5f; }
float tridentDamage() { return 8.0f; }

const Throwable* throwableFor(const std::string& itemName) {
    static const Throwable kThrown[] = {
        {"minecraft:snowball", Kind::Snowball, 1.5f, 0.0f, 4},
        {"minecraft:egg", Kind::Egg, 1.5f, 0.0f, 4},
        {"minecraft:ender_pearl", Kind::EnderPearl, 1.5f, 0.0f, 20},
        {"minecraft:experience_bottle", Kind::XpBottle, 0.7f, -20.0f, 4},
        {"minecraft:splash_potion", Kind::SplashPotion, 0.5f, -20.0f, 10},
        {"minecraft:lingering_potion", Kind::LingeringPotion, 0.5f, -20.0f, 10},
    };
    for (const Throwable& t : kThrown)
        if (itemName == t.item) return &t;
    return nullptr;
}

int arrowDespawnTicks() { return 1200; }
float punchStrength(int level) { return 0.4f + 0.6f * float(std::max(0, std::min(level, 5))); }
int flameTicks() { return 100; }

}  // namespace projrules
