#include "BlockCollision.h"
#include "Openables.h"
#include "WorldEdits.h"
#include "../Packets/BlockHash.h"
#include "../Packets/BlockPlacement.h"   // blockIsReplaceable
#include <cmath>
#include <unordered_map>

using namespace std;

namespace {
constexpr float kEps = 1e-4f;

string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool endsWith(const string& s, const char* suf) {
    const string t = suf;
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}

// Blocks with no collision box at all. Kept to names that are certain: a wrong entry here lets items drop through a
// real block, a missing entry only leaves an item resting on top of a flower, which is how it behaved before.
bool noCollision(const string& s) {
    static const char* const exact[] = {
        "torch", "redstone_torch", "unlit_redstone_torch", "soul_torch", "lever", "tripwire", "trip_wire",
        "tripwire_hook", "redstone_wire", "web", "cobweb", "vine", "fire", "soul_fire", "ladder",
        "short_grass", "tall_grass", "tallgrass", "fern", "large_fern", "deadbush", "dead_bush", "seagrass",
        "kelp", "sugar_cane", "reeds", "double_plant", "yellow_flower", "red_flower", "dandelion", "poppy",
        "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose",
        "torchflower", "rose_bush", "peony", "lilac", "sunflower", "pitcher_plant", "wall_sign", "standing_sign",
        "wall_banner", "standing_banner", "wheat", "carrots", "potatoes", "beetroot", "melon_stem", "pumpkin_stem",
        "sweet_berry_bush", "hanging_roots", "glow_lichen", "pink_petals", "nether_sprouts", "rail",
        "golden_rail", "detector_rail", "activator_rail", "light_block", "structure_void",
    };
    for (const char* e : exact) if (s == e) return true;
    return endsWith(s, "_sapling") || endsWith(s, "_tulip") || endsWith(s, "_torch") || endsWith(s, "_wall_sign") ||
           endsWith(s, "_standing_sign") || endsWith(s, "_button") || endsWith(s, "_pressure_plate") ||
           endsWith(s, "_coral_fan") || endsWith(s, "_coral_wall_fan") || endsWith(s, "_banner");
}

float computeTop(const string& name, int32_t hash) {
    const string s = bare(name);

    // Snow layers: 0.125 per layer. They count as replaceable for building, but an item still rests on them.
    if (s == "snow_layer") {
        for (int covered = 0; covered < 2; covered++)
            for (int h = 0; h < 8; h++)
                if (computeBlockHash(name, {{"covered_bit", BlockStateValue::ofByte(int8_t(covered))},
                                            {"height", BlockStateValue::ofInt(h)}}) == hash)
                    return 0.125f * float(h);
        return 0.0f;
    }
    if (blockIsReplaceable(name) || noCollision(s)) return 0.0f;
    const openables::Kind kind = openables::kindOf(name);
    if (kind == openables::Kind::Door || kind == openables::Kind::Trapdoor || kind == openables::Kind::Gate)
        return openables::collisionTop(name, hash);

    if (s == "carpet" || endsWith(s, "_carpet")) return 0.0625f;

    if (endsWith(s, "_slab") && !endsWith(s, "_double_slab")) {
        const auto half = [&](const char* v) {
            return computeBlockHash(name, {{"minecraft:vertical_half", BlockStateValue::ofString(v)}});
        };
        if (hash == half("bottom")) return 0.5f;
        return 1.0f;                       // top half, or a state layout this table does not know: full height
    }
    if (endsWith(s, "_fence") || endsWith(s, "_wall")) return 1.5f;
    return 1.0f;
}
}  // namespace

float blockCollisionTop(const string& blockName, int32_t blockHash) {
    static unordered_map<int32_t, float> cache;       // the hash identifies name + states
    auto it = cache.find(blockHash);
    if (it != cache.end()) return it->second;
    const float top = computeTop(blockName, blockHash);
    if (cache.size() < 100000) cache.emplace(blockHash, top);
    return top;
}

float collisionTopAt(int32_t x, int32_t y, int32_t z) {
    const string name = trueBlockAt(x, y, z);
    if (openables::kindOf(name) == openables::Kind::Door) return openables::doorTopAt(x, y, z);   // two halves
    return blockCollisionTop(name, trueBlockHashAt(x, y, z));
}

bool pointInCollision(float x, float y, float z) {
    const int32_t cx = (int32_t)floorf(x), cy = (int32_t)floorf(y), cz = (int32_t)floorf(z);
    const float local = y - float(cy);
    if (local < collisionTopAt(cx, cy, cz) - kEps) return true;
    const float below = collisionTopAt(cx, cy - 1, cz);          // fences / walls reach 0.5 into this cell
    return below > 1.0f && local < below - 1.0f - kEps;
}

float surfaceAbovePoint(float x, float y, float z) {
    const int32_t cx = (int32_t)floorf(x), cy = (int32_t)floorf(y), cz = (int32_t)floorf(z);
    const float local = y - float(cy);
    float surface = float(cy);                                    // nothing overlaps: stay where it is
    const float here = collisionTopAt(cx, cy, cz);
    if (local < here - kEps) surface = float(cy) + here;
    const float below = collisionTopAt(cx, cy - 1, cz);
    if (below > 1.0f && local < below - 1.0f - kEps) surface = max(surface, float(cy - 1) + below);
    return surface;
}

bool collisionSurfaceInCell(int32_t x, int32_t y, int32_t z, float& surface) {
    bool has = false;
    float best = 0.0f;
    const float here = collisionTopAt(x, y, z);
    if (here > 0.0f) { best = float(y) + here; has = true; }
    const float below = collisionTopAt(x, y - 1, z);
    if (below > 1.0f) {
        const float s = float(y - 1) + below;
        if (!has || s > best) { best = s; has = true; }
    }
    surface = best;
    return has;
}
