#include "MobPhysics.h"
#include <algorithm>
#include <cmath>

using namespace std;

namespace mobs {
namespace {

constexpr float kEps = 1e-3f;
constexpr float kWalk = 0.06f;          // blocks per tick
constexpr float kPanic = 0.13f;
float pathSpeed(const string& type) {
    if (type == "minecraft:spider") return 0.14f;
    if (type == "minecraft:zombie" || type == "minecraft:skeleton" || type == "minecraft:creeper") return 0.11f;
    return 0.09f;
}
constexpr float kJump = 0.42f;          // vanilla jump speed: rises about 1.25 blocks
constexpr float kStepUp = 0.6f;         // walked up without jumping
constexpr float kMaxRise = 1.125f;      // a block, plus one snow layer
constexpr float kDeg = 3.14159265f / 180.0f;

int32_t cell(float v) { return int32_t(floorf(v)); }

// A stair is a half block with a full half on one side: full height only when the box reaches over that side.
float stairTop(const MobWorld& w, int32_t bx, int32_t by, int32_t bz, float x, float z, float h) {
    const int dir = w.stair ? w.stair(bx, by, bz) : -1;
    if (dir < 0) return 1.0f;
    const bool high = dir == 0 ? x + h > float(bx) + 0.5f : dir == 1 ? x - h < float(bx) + 0.5f :
                      dir == 2 ? z + h > float(bz) + 0.5f : z - h < float(bz) + 0.5f;
    return high ? 1.0f : 0.5f;
}

// The highest surface among the blocks that overlap the mob's box; false when the box is free.
bool overlap(const MobWorld& w, const Size& s, float x, float y, float z, float& surface) {
    const float h = s.width / 2 - kEps;
    bool hit = false;
    for (int32_t bx = cell(x - h); bx <= cell(x + h); bx++)
        for (int32_t bz = cell(z - h); bz <= cell(z + h); bz++)
            for (int32_t by = cell(y) - 1; by <= cell(y + s.height - kEps); by++) {   // -1: fences reach up
                float t = w.top(bx, by, bz);
                if (t == 1.0f) t = stairTop(w, bx, by, bz, x, z, h);
                if (t <= 0 || float(by) >= y + s.height - kEps || float(by) + t <= y + kEps) continue;
                if (!hit || float(by) + t > surface) surface = float(by) + t;
                hit = true;
            }
    return hit;
}
bool isFree(const MobWorld& w, const Size& s, float x, float y, float z) {
    float unused = 0;
    return !overlap(w, s, x, y, z, unused);
}
bool entersOk(const MobWorld& w, float x, float z) { return !w.canEnter || w.canEnter(cell(x), cell(z)); }

float wrap(float a) {                                   // -180 .. 180
    a = fmodf(a + 180.0f, 360.0f);
    if (a < 0) a += 360.0f;
    return a - 180.0f;
}
float turnTowards(float from, float to, float most) { return wrap(from + max(-most, min(most, wrap(to - from)))); }

// The liquid the mob is in, and how deep its feet are below the surface.
Liquid liquidAt(const MobWorld& w, const Mob& m, const Size& s, float& depth) {
    depth = 0;
    Liquid found = Liquid::None;
    for (int32_t y = cell(m.y); y <= cell(m.y + s.height); y++) {
        float height = 0;
        const Liquid l = w.liquid ? w.liquid(cell(m.x), y, cell(m.z), height) : Liquid::None;
        if (l == Liquid::None || float(y) + height <= m.y) { if (found != Liquid::None) break; continue; }
        found = l;
        depth = float(y) + height - m.y;
    }
    return found;
}

// Is this column lava, or a drop of more than 3 blocks onto no water?
bool dangerAt(const MobWorld& w, float x, float y, float z) {
    const int32_t cx = cell(x), cz = cell(z), feet = cell(y + kEps);
    float height = 0;
    if (w.liquid && w.liquid(cx, feet + 1, cz, height) == Liquid::Lava) return true;   // lava on top of a step
    for (int32_t by = feet; by >= feet - 4; by--) {
        const Liquid l = w.liquid ? w.liquid(cx, by, cz, height) : Liquid::None;
        if (l != Liquid::None) return l == Liquid::Lava;
        const float t = w.top(cx, by, cz);
        if (t > 0) return y - (float(by) + t) > 3.0f + kEps;
    }
    return true;
}
// Looks just past the front of the box, at its middle and both corners.
bool dangerAhead(const MobWorld& w, const Mob& m, const Size& s) {
    const float fx = -sinf(m.yaw * kDeg), fz = cosf(m.yaw * kDeg), h = s.width / 2 - kEps;
    for (float side : {-h, 0.0f, h}) {
        const float x = m.x + fx * (h + 0.15f) - fz * side, z = m.z + fz * (h + 0.15f) + fx * side;
        if (dangerAt(w, x, m.y, z)) return true;
    }
    return false;
}

// A block was placed or fell into the mob: move it to the nearest free spot, if there is one close by.
bool unstick(Mob& m, const MobWorld& w, const Size& s) {
    for (float up : {0.0f, 0.5f, 1.0f})
        for (float dist : {0.25f, 0.5f, 0.75f, 1.0f})
            for (int dir = 0; dir < 5; dir++) {         // 4 = straight up
                const float dx = dir == 0 ? dist : dir == 1 ? -dist : 0.0f, dz = dir == 2 ? dist : dir == 3 ? -dist : 0.0f;
                const float x = m.x + dx, z = m.z + dz, y = m.y + up + (dir == 4 ? dist : 0.0f);
                if (entersOk(w, x, z) && isFree(w, s, x, y, z)) { m.x = x; m.y = y; m.z = z; m.vy = 0; return true; }
            }
    return false;
}

// One horizontal axis. Returns false when a wall stops the mob.
bool moveSide(Mob& m, const MobWorld& w, const Size& s, float dx, float dz, bool swimming) {
    if (dx == 0 && dz == 0) return true;
    const float x = m.x + dx, z = m.z + dz;
    if (!entersOk(w, x, z)) return false;
    float surface = 0;
    if (!overlap(w, s, x, m.y, z, surface)) { m.x = x; m.z = z; return true; }
    const float rise = surface - m.y;
    if (rise > kMaxRise || !isFree(w, s, x, surface + kEps, z) || !isFree(w, s, m.x, surface + kEps, m.z)) return false;
    if (m.onGround && rise <= kStepUp) { m.x = x; m.z = z; m.y = surface; return true; }
    if (m.onGround) m.vy = kJump;                       // the move itself happens once the feet are high enough
    else if (swimming) m.vy = 0.3f;                     // climb out onto the bank
    return true;
}

void moveVertical(Mob& m, const MobWorld& w, const Size& s) {
    float left = m.vy;
    m.onGround = false;
    while (left != 0) {                                 // small pieces, so nothing is skipped over
        const float d = max(-0.4f, min(0.4f, left));
        left -= d;
        float surface = 0;
        if (!overlap(w, s, m.x, m.y + d, m.z, surface)) { m.y += d; continue; }
        if (d < 0) {
            if (surface <= m.y + kEps) m.y = surface;
            m.onGround = true;
        }
        m.vy = 0;
        return;
    }
    if (m.vy <= 0 && !isFree(w, s, m.x, m.y - 2 * kEps, m.z)) m.onGround = true;
}

void decide(Mob& m, mt19937& rng, bool wander) {
    auto pick = [&](int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng); };
    if (m.panicTicks > 0) {                             // run about, changing direction often
        m.headOffset = 0;
        m.walkTicks = 2;
        if (--m.thinkTicks <= 0) { m.targetYaw = float(pick(-180, 179)); m.thinkTicks = pick(15, 30); }
        if (--m.panicTicks == 0) { m.walkTicks = 0; m.thinkTicks = 20; }
        return;
    }
    if (!wander) m.walkTicks = 0;
    if (--m.thinkTicks > 0) return;
    if (m.walkTicks <= 0 && wander && pick(0, 1) == 0) {
        m.targetYaw = float(pick(-180, 179));
        m.walkTicks = pick(40, 120);
        m.thinkTicks = m.walkTicks + pick(20, 60);
        m.headOffset = 0;
    } else {                                            // stand and look around
        m.headOffset = float(pick(-50, 50));
        m.thinkTicks = pick(30, 90);
    }
}

// Walks towards the next waypoint. The path was checked when it was made, so there is no ledge test here.
void followPath(Mob& m, const MobWorld& w, const Size& s, Liquid liquid) {
    while (m.pathAt < m.path.size()) {
        const Mob::Point& p = m.path[m.pathAt];
        const float dx = p.x - m.x, dz = p.z - m.z, d = sqrtf(dx * dx + dz * dz);
        if (d < 0.04f && fabs(m.y - p.y) < 0.6f && (m.onGround || liquid != Liquid::None)) {
            m.pathAt++;
            m.bestDistance = 1e9f;
            m.stuckTicks = 0;
            continue;
        }
        if (d < m.bestDistance - 0.02f) { m.bestDistance = d; m.stuckTicks = 0; }
        else if (++m.stuckTicks > 60) break;                   // something changed: give up, a new search may follow
        if (d >= 0.04f) {
            m.targetYaw = atan2f(-dx, dz) / kDeg;
            m.yaw = turnTowards(m.yaw, m.targetYaw, 30.0f);
            const float speed = min(d, pathSpeed(m.type) * (liquid == Liquid::None ? 1.0f : 0.5f));
            const float px = m.x, pz = m.z;
            moveSide(m, w, s, dx / d * speed, 0, liquid != Liquid::None);
            moveSide(m, w, s, 0, dz / d * speed, liquid != Liquid::None);
            // A spider that could not move towards somewhere further off has a wall in the way: it climbs.
            if (m.type == "minecraft:spider" && d > 0.3f && fabs(m.x - px) + fabs(m.z - pz) < speed * 0.3f) {
                m.vy = 0.2f;
                m.climbing = true;
                m.stuckTicks = 0;
            }
            if (m.onGround && liquid == Liquid::None) m.stepDistance += fabs(m.x - px) + fabs(m.z - pz);
            if (m.stepDistance >= 1.0f) { m.stepDistance = 0; m.events |= kStep; }
        }
        return;
    }
    m.path.clear();
    m.pathAt = 0;
    m.stuckTicks = 0;
    m.bestDistance = 1e9f;
}

}  // namespace

bool supportIn(const MobWorld& w, const Size& s, float x, float z, int32_t by, float& surface) {
    const float h = s.width / 2 - kEps;
    bool hit = false;
    for (int32_t bx = cell(x - h); bx <= cell(x + h); bx++)
        for (int32_t bz = cell(z - h); bz <= cell(z + h); bz++)
            for (int32_t y = by - 1; y <= by; y++) {            // by-1: a fence reaches into this layer
                float t = w.top(bx, y, bz);
                if (t == 1.0f) t = stairTop(w, bx, y, bz, x, z, h);
                const float top = float(y) + t;
                if (t <= 0 || top <= float(by) + kEps) continue;
                if (!hit || top > surface) surface = top;
                hit = true;
            }
    return hit;
}

bool fits(const MobWorld& w, const string& type, float x, float y, float z) { return isFree(w, sizeOf(type), x, y, z); }

bool step(Mob& m, const MobWorld& w, mt19937& rng, bool wander) {
    const Size s = sizeOf(m.type);
    if (m.hurtTicks > 0) m.hurtTicks--;
    if (m.playerHurtTicks > 0) m.playerHurtTicks--;
    if (m.repathTicks > 0) m.repathTicks--;
    m.climbing = false;
    const bool dying = m.deadTicks > 0;
    if (dying && --m.deadTicks == 0) return false;
    if (!isFree(w, s, m.x, m.y, m.z) && !unstick(m, w, s)) { m.vy = 0; m.walkTicks = 0; m.fallDistance = 0; return true; }   // buried: wait

    float depth = 0;
    const Liquid liquid = liquidAt(w, m, s, depth);
    if (liquid == Liquid::Water) m.fireTicks = 0;
    if (liquid == Liquid::Lava) m.fireTicks = max(m.fireTicks, 100);
    if (m.fireTicks > 0 && --m.fireTicks % 20 == 0) damage(m, 1.0f);
    m.burning = liquid == Liquid::Lava || m.fireTicks > 0;
    if (liquid == Liquid::Lava) damage(m, 4.0f);

    if (m.panicTicks > 0 || m.deadTicks > 0) { m.path.clear(); m.pathAt = 0; }    // fleeing beats walking anywhere
    const bool following = !dying && m.deadTicks == 0 && !m.path.empty();
    if (following) {
        m.walkTicks = 0;
        m.headOffset = 0;
        followPath(m, w, s, liquid);
        m.headYaw = turnTowards(m.headYaw, m.yaw, 30.0f);
    }
    if (!dying && m.deadTicks == 0) {
        if (!following) decide(m, rng, wander && !m.follow && !m.hasGoal && !m.target);
        const bool panic = m.panicTicks > 0;
        bool walking = m.walkTicks > 0;
        if (walking) {
            m.walkTicks--;
            m.yaw = turnTowards(m.yaw, m.targetYaw, panic ? 30.0f : 10.0f);
            walking = fabs(wrap(m.targetYaw - m.yaw)) < 45.0f;       // turn first, then walk
        }
        m.headYaw = turnTowards(m.headYaw, wrap(m.yaw + m.headOffset), panic ? 40.0f : 15.0f);
        const float neck = wrap(m.headYaw - m.yaw);                  // the head never turns further than this from the body
        if (fabs(neck) > 60.0f) m.headYaw = wrap(m.yaw + (neck > 0 ? 60.0f : -60.0f));

        if (walking) {
            const float speed = (panic ? kPanic : kWalk) * (liquid == Liquid::None ? 1.0f : 0.5f);
            const float dx = -sinf(m.yaw * kDeg) * speed, dz = cosf(m.yaw * kDeg) * speed;
            bool ok = !((m.onGround || liquid != Liquid::None) && dangerAhead(w, m, s));
            if (ok) {
                const float px = m.x, pz = m.z;
                const bool x = moveSide(m, w, s, dx, 0, liquid != Liquid::None);
                const bool z = moveSide(m, w, s, 0, dz, liquid != Liquid::None);
                ok = x || z;
                if (!x || !z) m.targetYaw = wrap(m.targetYaw + (uniform_int_distribution<int>(0, 1)(rng) ? 15.0f : -15.0f));
                if (m.onGround && liquid == Liquid::None) m.stepDistance += fabs(m.x - px) + fabs(m.z - pz);
                if (m.stepDistance >= 1.0f) { m.stepDistance = 0; m.events |= kStep; }
            }
            if (!ok) { m.walkTicks = 0; m.thinkTicks = panic ? 1 : 10; }
        }
        if (--m.ambientTicks <= 0) {
            m.events |= kAmbient;
            m.ambientTicks = uniform_int_distribution<int>(160, 400)(rng);
        }
    }

    if (m.kx != 0 || m.kz != 0) {                                // knockback, dying away
        moveSide(m, w, s, m.kx, 0, false);
        moveSide(m, w, s, 0, m.kz, false);
        m.kx *= 0.6f; m.kz *= 0.6f;
        if (fabs(m.kx) + fabs(m.kz) < 0.02f) m.kx = m.kz = 0;
    }

    if (liquid == Liquid::Water) {                               // swim: rise until mostly submerged, then bob
        m.vy = m.vy * 0.8f + (depth > s.height * 0.6f ? 0.03f : -0.02f);
    } else if (liquid == Liquid::Lava) {                         // sink slowly
        m.vy = m.vy * 0.5f - 0.02f;
    }
    const float before = m.y;
    moveVertical(m, w, s);
    if (m.y < before) m.fallDistance += before - m.y;
    if (liquid != Liquid::None || m.y > before) m.fallDistance = 0;
    if (m.onGround) {
        if (m.fallDistance > 3.0f && m.type != "minecraft:chicken") damage(m, ceilf(m.fallDistance - 3.0f - kEps));
        m.fallDistance = 0;
    }
    if (liquid == Liquid::None) {                                // gravity acts after the move, as in vanilla
        m.vy = (m.vy - 0.08f) * 0.98f;
        if (m.type == "minecraft:chicken" && m.vy < -0.1f) m.vy = -0.1f;    // chickens flutter down
    }
    return m.y > float(w.minY - 64);
}

}  // namespace mobs
