#pragma once
// A* over the places a mob can stand, on the same collision rules as MobPhysics (walls, fences, one-block steps,
// slabs, stairs, drops of at most 3, no lava). Bounded by the number of places examined and by the path length, so one
// search has a fixed worst case. No networking and no globals.
#include "MobPhysics.h"

namespace mobs {

struct PathResult {
    std::vector<Mob::Point> points;     // starts with the cell the mob is in; empty when there is no way
    bool reached = false;               // false with points: the closest place found within the limits
    int examined = 0;
};

PathResult findPath(const MobWorld& world, const std::string& type, const Mob::Point& from, const Mob::Point& to,
                    int maxNodes, int maxLength);

}  // namespace mobs
