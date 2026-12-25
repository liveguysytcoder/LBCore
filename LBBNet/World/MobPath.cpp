#include "MobPath.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <queue>
#include <unordered_map>

using namespace std;

namespace mobs {
namespace {

int32_t cell(float v) { return int32_t(floorf(v)); }

uint64_t pack(int32_t x, int32_t y, int32_t z) {
    return (uint64_t(uint32_t(x) & 0x3FFFFFF) << 38) | (uint64_t(uint32_t(z) & 0x3FFFFFF) << 12) | (uint64_t(y + 2048) & 0xFFF);
}

struct Node { int32_t x, z; float y; float cost; int parent; int length; bool done; };

float estimate(int32_t x, float y, int32_t z, const Mob::Point& to) {
    const float dx = fabs(float(x) + 0.5f - to.x), dz = fabs(float(z) + 0.5f - to.z);
    return max(dx, dz) + 0.414f * min(dx, dz) + 0.5f * fabs(y - to.y);
}

// One search asks for the same blocks over and over: remember the answers.
MobWorld cached(const MobWorld& w) {
    MobWorld c = w;
    auto tops = make_shared<unordered_map<uint64_t, float>>();
    auto stairs = make_shared<unordered_map<uint64_t, int>>();
    c.top = [&w, tops](int32_t x, int32_t y, int32_t z) {
        const auto at = tops->emplace(pack(x, y, z), 0.0f);
        if (at.second) at.first->second = w.top(x, y, z);
        return at.first->second;
    };
    if (w.stair)
        c.stair = [&w, stairs](int32_t x, int32_t y, int32_t z) {
            const auto at = stairs->emplace(pack(x, y, z), -1);
            if (at.second) at.first->second = w.stair(x, y, z);
            return at.first->second;
        };
    return c;
}

// Where a mob coming from height `from` would stand in the column (x, z).
bool standAt(const MobWorld& w, const string& type, const Size& s, int32_t x, int32_t z, float from, float& feet) {
    if (w.canEnter && !w.canEnter(x, z)) return false;
    const float cx = float(x) + 0.5f, cz = float(z) + 0.5f;
    for (int32_t by = cell(from + 0.01f) + 1; by >= cell(from) - 4 && by >= w.minY - 1; by--) {
        float top = 0;
        if (!supportIn(w, s, cx, cz, by, top)) continue;
        if (top - from > 1.13f || from - top > 3.01f || !fits(w, type, cx, top, cz)) continue;
        if (w.liquid) {                                         // no lava, and nothing deep enough to float in
            float height = 0;
            if (w.liquid(x, cell(top + 0.01f), z, height) == Liquid::Lava) return false;
            if (w.liquid(x, cell(top + 0.01f) - 1, z, height) == Liquid::Lava && top - floorf(top) < 0.01f) return false;
            if (w.liquid(x, cell(top + 1.0f), z, height) != Liquid::None) return false;
        }
        feet = top;
        return true;
    }
    return false;
}

}  // namespace

PathResult findPath(const MobWorld& world, const string& type, const Mob::Point& from, const Mob::Point& to,
                    int maxNodes, int maxLength) {
    PathResult result;
    if (!isfinite(from.x) || !isfinite(from.y) || !isfinite(from.z) || !isfinite(to.x) || !isfinite(to.y) ||
        !isfinite(to.z) || fabs(to.x) > 3e7f || fabs(to.z) > 3e7f || maxNodes < 1 || maxLength < 1)
        return result;
    const MobWorld w = cached(world);
    const Size s = sizeOf(type);
    const int32_t goalX = cell(to.x), goalZ = cell(to.z);

    vector<Node> nodes;
    unordered_map<uint64_t, int> index;
    typedef pair<float, int> Open;
    priority_queue<Open, vector<Open>, greater<Open>> open;
    const auto key = [](int32_t x, float y, int32_t z) { return pack(x, int32_t(floorf(y * 4.0f)), z); };

    nodes.push_back({cell(from.x), cell(from.z), from.y, 0, -1, 0, false});
    index[key(nodes[0].x, from.y, nodes[0].z)] = 0;
    open.push({estimate(nodes[0].x, from.y, nodes[0].z, to), 0});
    int best = 0, goal = -1;
    float bestEstimate = estimate(nodes[0].x, from.y, nodes[0].z, to);

    static const int kStep[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    while (!open.empty() && result.examined < maxNodes) {
        const int at = open.top().second;
        open.pop();
        if (nodes[size_t(at)].done) continue;
        nodes[size_t(at)].done = true;
        result.examined++;
        const Node n = nodes[size_t(at)];
        if (n.x == goalX && n.z == goalZ && fabs(n.y - to.y) <= 1.6f) { goal = at; break; }
        const float e = estimate(n.x, n.y, n.z, to);
        if (e < bestEstimate) { bestEstimate = e; best = at; }
        if (n.length >= maxLength) continue;

        for (int d = 0; d < 8; d++) {
            const int32_t x = n.x + kStep[d][0], z = n.z + kStep[d][1];
            float y = 0;
            if (!standAt(w, type, s, x, z, n.y, y)) continue;
            const float hx = float(n.x) + 0.5f, hz = float(n.z) + 0.5f;
            const float rise = y - n.y;
            if (d >= 4) {                                       // diagonal: only on the flat, past two free corners
                float a = 0, b = 0;
                if (fabs(rise) > 0.01f || !standAt(w, type, s, x, n.z, n.y, a) || !standAt(w, type, s, n.x, z, n.y, b) ||
                    fabs(a - n.y) > 0.01f || fabs(b - n.y) > 0.01f)
                    continue;
            }
            // Jumping needs headroom above where the mob is; dropping needs room to walk off the edge.
            if (rise > 0.6f && !(w.stair && w.stair(x, cell(y - 0.01f), z) >= 0) && !fits(w, type, hx, y, hz)) continue;
            if (rise < -0.01f && !fits(w, type, float(x) + 0.5f, n.y, float(z) + 0.5f)) continue;
            const float cost = n.cost + (d >= 4 ? 1.414f : 1.0f) + (rise > 0.6f ? 0.5f : 0.0f) + (rise < -0.6f ? 0.5f : 0.0f);
            const auto found = index.find(key(x, y, z));
            if (found == index.end()) {
                index[key(x, y, z)] = int(nodes.size());
                nodes.push_back({x, z, y, cost, at, n.length + 1, false});
                open.push({cost + estimate(x, y, z, to), int(nodes.size()) - 1});
            } else {
                Node& other = nodes[size_t(found->second)];
                if (other.done || other.cost <= cost) continue;
                other.cost = cost; other.parent = at; other.length = n.length + 1;
                open.push({cost + estimate(x, y, z, to), found->second});
            }
        }
    }

    result.reached = goal >= 0;
    int end = goal >= 0 ? goal : best;
    // Not there: walking part of the way is only useful when it gets noticeably closer.
    if (goal < 0 && estimate(nodes[0].x, nodes[0].y, nodes[0].z, to) - bestEstimate < 2.0f) return result;
    for (; end >= 0; end = nodes[size_t(end)].parent) {
        const Node& n = nodes[size_t(end)];
        result.points.push_back({float(n.x) + 0.5f, n.y, float(n.z) + 0.5f});
    }
    reverse(result.points.begin(), result.points.end());
    return result;
}

}  // namespace mobs
