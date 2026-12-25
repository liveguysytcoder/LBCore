#include "MobCombat.h"
#include "MobPath.h"
#include <algorithm>
#include <cmath>

using namespace std;

namespace mobs {
namespace {

int32_t cell(float v) { return int32_t(floorf(v)); }
constexpr float kDeg = 3.14159265f / 180.0f;

// Can the mob simply walk (or, for a spider, climb) in a straight line? No long drops, no lava, no walls.
bool straightWay(const CombatWorld& c, const Mob& m, float tx, float tz) {
    const Size s = sizeOf(m.type);
    const bool climbs = m.type == "minecraft:spider";
    const float dx = tx - m.x, dz = tz - m.z, d = sqrtf(dx * dx + dz * dz);
    if (d > kForgetRange) return false;
    float y = m.y;
    const int n = max(1, int(ceilf(d / 0.5f)));
    for (int i = 1; i <= n; i++) {
        const float x = m.x + dx * float(i) / float(n), z = m.z + dz * float(i) / float(n);
        if (!fits(c.w, m.type, x, y, z)) {
            if (fits(c.w, m.type, x, y + 1.05f, z)) y += 1.0f;
            else if (climbs) continue;
            else return false;
        }
        float surface = 0, height = 0;
        bool floor = false;
        for (int32_t by = cell(y + 0.01f); by >= cell(y) - 3 && !floor; by--) {
            const Liquid l = c.w.liquid ? c.w.liquid(cell(x), by, cell(z), height) : Liquid::None;
            if (l == Liquid::Lava) return false;
            if (l == Liquid::Water) { floor = true; surface = y; }
            else floor = supportIn(c.w, s, x, z, by, surface);
        }
        if (!floor) return false;
        y = min(y, surface);
    }
    return true;
}

void stop(Mob& m) { m.path.clear(); m.pathAt = 0; }

void face(Mob& m, float x, float z) {
    m.yaw = m.targetYaw = m.headYaw = atan2f(-(x - m.x), z - m.z) / kDeg;
}

void walkTo(Mob& m, const CombatWorld& c, float x, float y, float z, int& searches) {
    if (fabs(y - m.y) < 1.6f && straightWay(c, m, x, z)) {
        if (m.path.size() != 1) { m.bestDistance = 1e9f; m.stuckTicks = 0; }
        m.path = {{x, y, z}};
        m.pathAt = 0;
        m.goal = {x, y, z};
        return;
    }
    if (!m.path.empty() && m.path.size() > 1 && hypot(x - m.goal.x, z - m.goal.z) < 2.0f) return;
    if (m.repathTicks > 0 || searches <= 0) return;
    searches--;
    m.repathTicks = 20;
    m.goal = {x, y, z};
    const PathResult r = findPath(c.w, m.type, {m.x, m.y, m.z}, m.goal, c.pathNodes, c.pathLength);
    m.path = r.points;
    m.pathAt = 0;
    m.stuckTicks = 0;
    m.bestDistance = 1e9f;
}

}  // namespace

bool canSee(const MobWorld& w, float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = bx - ax, dy = by - ay, dz = bz - az, d = sqrtf(dx * dx + dy * dy + dz * dz);
    const int n = min(400, int(ceilf(d / 0.2f)));
    for (int i = 1; i < n; i++) {
        const float t = float(i) / float(n), x = ax + dx * t, y = ay + dy * t, z = az + dz * t;
        const float top = w.top(cell(x), cell(y), cell(z));
        if (top > 0 && y - floorf(y) < top) return false;
    }
    return true;
}

bool skyAbove(const CombatWorld& c, int32_t x, int32_t y, int32_t z) {
    const int32_t top = c.scanTop(x, z);
    for (int32_t at = y; at <= top; at++) {
        const string n = c.block(x, at, z);
        if (n == "minecraft:air" || n.find("glass") != string::npos) continue;
        if (n.find("leaves") != string::npos || c.w.top(x, at, z) > 0) return false;
    }
    return true;
}

float meleeDamage(const string& type, int difficulty) {
    if (difficulty <= 0) return 0;
    if (type == "minecraft:zombie") return difficulty == 1 ? 2.5f : difficulty == 2 ? 3.0f : 4.5f;
    if (type == "minecraft:spider") return difficulty >= 3 ? 3.0f : 2.0f;
    return 0;
}

Action think(Mob& m, const CombatWorld& c, const vector<Target>& targets, int& searches, mt19937& rng) {
    Action out;
    if (!isHostile(m.type) || m.deadTicks > 0) { m.fuse = 0; return out; }
    if (m.attackTicks > 0) m.attackTicks--;
    const Size s = sizeOf(m.type);

    // Daylight: the undead burn under open sky unless they stand in water. Spiders are calm in it.
    if (m.sunTicks-- <= 0) {
        m.sunTicks = 10;
        m.bright = c.day && skyAbove(c, cell(m.x), cell(m.y + s.height), cell(m.z));
        float height = 0;
        if (m.bright && (m.type == "minecraft:zombie" || m.type == "minecraft:skeleton") && m.fireTicks <= 20 &&
            !(c.w.liquid && c.w.liquid(cell(m.x), cell(m.y + 0.1f), cell(m.z), height) == Liquid::Water))
            m.fireTicks = 161;
    }
    if (c.difficulty <= 0) { m.target = 0; m.fuse = 0; return out; }

    const auto distance = [&](const Target& t) {
        const float dx = t.x - m.x, dy = t.y - m.y, dz = t.z - m.z;
        return sqrtf(dx * dx + dy * dy + dz * dz);
    };
    const auto sees = [&](const Target& t) { return canSee(c.w, m.x, m.y + s.height * 0.85f, m.z, t.x, t.y + 1.62f, t.z); };

    const Target* hunted = nullptr;
    for (const Target& t : targets)
        if (t.id == m.target && t.dimension == m.dimension && distance(t) <= kForgetRange) hunted = &t;
    if (!hunted && m.target) { m.target = 0; stop(m); }

    // A spider in daylight only attacks whoever attacked it.
    const bool calm = m.type == "minecraft:spider" && m.bright;
    if (calm && hunted && hunted->id != m.provokedBy) { m.target = 0; hunted = nullptr; stop(m); }
    if (!hunted) {
        float best = 1e9f;
        for (const Target& t : targets) {
            const float d = distance(t);
            const bool provoked = t.id == m.provokedBy;
            if (t.dimension != m.dimension || d > (provoked ? kForgetRange : kDetectRange) || d >= best) continue;
            if (!provoked && (calm || !sees(t))) continue;
            best = d;
            hunted = &t;
        }
        if (hunted) { m.target = hunted->id; m.unseenTicks = 0; }
    }
    if (!hunted) { m.fuse = max(0, m.fuse - 1); return out; }

    const float dx = hunted->x - m.x, dz = hunted->z - m.z, flat = sqrtf(dx * dx + dz * dz), dy = hunted->y - m.y;
    const bool seen = sees(*hunted);
    m.unseenTicks = seen ? 0 : m.unseenTicks + 1;
    if (m.unseenTicks > 200) { m.target = 0; m.provokedBy = 0; m.fuse = 0; stop(m); return out; }
    m.walkTicks = 0;
    m.headOffset = 0;
    m.thinkTicks = 10;
    out.target = hunted->id;

    if (m.type == "minecraft:creeper") {
        const float d = distance(*hunted);
        if (seen && (d <= 3.0f || (m.fuse > 0 && d <= 7.0f))) {
            stop(m);
            face(m, hunted->x, hunted->z);
            if (++m.fuse >= kFuseTicks) out.explode = true;
        } else {
            if (m.fuse > 0) m.fuse--;
            walkTo(m, c, hunted->x, hunted->y, hunted->z, searches);
        }
        return out;
    }
    if (m.type == "minecraft:skeleton" && seen && flat <= 15.0f) {
        if (flat < 4.0f && straightWay(c, m, m.x - dx / max(flat, 0.1f) * 2, m.z - dz / max(flat, 0.1f) * 2))
            walkTo(m, c, m.x - dx / max(flat, 0.1f) * 2, m.y, m.z - dz / max(flat, 0.1f) * 2, searches);   // back off
        else if (flat > 10.0f) walkTo(m, c, hunted->x, hunted->y, hunted->z, searches);
        else { stop(m); face(m, hunted->x, hunted->z); }
        if (m.attackTicks == 0) {
            out.shoot = true;
            m.attackTicks = c.difficulty >= 3 ? 30 : 45;
        }
        return out;
    }

    // Melee: zombie, spider, and a skeleton that has to get to a place it can shoot from.
    const float reach = s.width / 2 + 1.1f;
    const bool close = flat <= reach && dy < s.height && dy > -1.8f;
    if (close && seen && m.type != "minecraft:skeleton") {
        stop(m);
        face(m, hunted->x, hunted->z);
        if (m.attackTicks == 0) { out.melee = true; m.attackTicks = 20; }
        return out;
    }
    if (m.type == "minecraft:spider" && seen && m.onGround && flat > 2.0f && flat < 4.0f &&
        uniform_int_distribution<int>(0, 14)(rng) == 0) {                       // leap at the player
        m.vy = 0.4f;
        m.kx = dx / flat * 0.45f;
        m.kz = dz / flat * 0.45f;
        m.onGround = false;
    }
    walkTo(m, c, hunted->x, hunted->y, hunted->z, searches);
    return out;
}

}  // namespace mobs
