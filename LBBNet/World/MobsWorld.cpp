// Connects mob physics to the blocks that are really in the world.
#include "MobPhysics.h"
#include "BlockCollision.h"
#include "BlockUpgrade.h"
#include "Openables.h"
#include "Dimension.h"
#include "ImportedWorld.h"
#include "Liquids.h"
#include "WorldEdits.h"
#include "../Packets/BlockHash.h"
#include <iostream>
#include <unordered_map>

using namespace std;

namespace mobs {
namespace {

bool endsWith(const string& s, const char* suffix) {
    const string t = suffix;
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}
}  // namespace

bool doorState(const string& name, int32_t hash, DoorState& out) {
    const openables::Kind kind = openables::kindOf(name);
    BlockDesc b;
    if ((kind != openables::Kind::Door && kind != openables::Kind::Gate) || !decodeBlockHash(name, hash, b) ||
        !b.states.count("open_bit"))
        return false;
    out.open = b.states["open_bit"].i != 0;
    out.openable = kind == openables::Kind::Door && name != "minecraft:iron_door";
    b.states["open_bit"].i = 1;
    out.openHash = blockDescHash(b);
    return true;
}

int stairDirection(const string& name, int32_t hash) {
    if (!endsWith(name, "_stairs")) return -1;
    static unordered_map<int32_t, int> cache;
    const auto found = cache.find(hash);
    if (found != cache.end()) return found->second;
    static const char* const kCorner[] = {"none", "inner_left", "inner_right", "outer_left", "outer_right", nullptr};
    int result = -1;
    bool known = false;
    for (int dir = 0; dir < 4 && !known; dir++)
        for (int down = 0; down < 2 && !known; down++)
            for (const char* corner : kCorner) {                 // corners collide like straight stairs here
                vector<pair<string, BlockStateValue>> v{{"upside_down_bit", BlockStateValue::ofByte(int8_t(down))},
                                                        {"weirdo_direction", BlockStateValue::ofInt(dir)}};
                if (corner) v.push_back({"minecraft:corner", BlockStateValue::ofString(corner)});
                if (computeBlockHash(name, v) != hash) continue;
                known = true;
                result = down ? -1 : dir;                        // an upside-down stair has a full top
                break;
            }
    if (!known) cout << "[Mobs] unknown block state for " << name << " (" << hash << "); mobs treat it as a full block\n";
    if (cache.size() < 4096) cache.emplace(hash, result);
    return result;
}

MobWorld realWorld(bool throughDoors) {
    MobWorld w;
    w.minY = dimensionMinY();
    w.maxY = dimensionMaxY();
    w.top = [throughDoors](int32_t x, int32_t y, int32_t z) {
        if (y < dimensionMinY() || y > dimensionMaxY()) return 0.0f;
        const float t = collisionTopAt(x, y, z);
        if (t <= 0) return t;
        // collisionTopAt already knows open doors, gates and trapdoors. Only shut hand doors are special for a mob.
        const string name = trueBlockAt(x, y, z);
        DoorState d;
        if (throughDoors && openables::kindOf(name) == openables::Kind::Door &&
            doorState(name, trueBlockHashAt(x, y, z), d) && d.openable)
            return 0.0f;
        return t;
    };
    w.stair = [](int32_t x, int32_t y, int32_t z) {
        const string name = trueBlockAt(x, y, z);
        return endsWith(name, "_stairs") ? stairDirection(name, trueBlockHashAt(x, y, z)) : -1;
    };
    w.liquid = [](int32_t x, int32_t y, int32_t z, float& height) {
        const liquid::Cell c = liquid::cellAt(x, y, z);
        if (c.fluid.kind == liquid::Kind::None) return Liquid::None;
        float above = 0;
        const bool full = liquid::cellAt(x, y + 1, z).fluid.kind == c.fluid.kind;
        above = full ? 1.0f : float(c.fluid.amount > 8 ? 8 : c.fluid.amount) / 9.0f;
        height = above;
        return c.fluid.kind == liquid::Kind::Water ? Liquid::Water : Liquid::Lava;
    };
    w.canEnter = [](int32_t x, int32_t z) {
        // An Overworld column the map does not hold is not "air": mobs must not walk off the edge of the map.
        return !(importedWorldActive() && currentDimension() == kOverworld && importedTopSubChunk(x >> 4, z >> 4) < -4);
    };
    return w;
}

}  // namespace mobs
