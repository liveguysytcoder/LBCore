#include "MobRules.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

using namespace std;

namespace mobs {
namespace {

int pick(mt19937& rng, int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng); }
bool has(const string& s, const char* part) { return s.find(part) != string::npos; }
bool in(int v, initializer_list<int> list) { return std::find(list.begin(), list.end(), v) != list.end(); }

int emittedLight(const string& name) {
    const string n = name.rfind("minecraft:", 0) == 0 ? name.substr(10) : name;
    if (n == "soul_torch" || n == "soul_lantern" || n == "soul_campfire") return 10;
    if (n == "torch" || n == "end_rod") return 14;
    if (n == "glowstone" || n == "lantern" || n == "sea_lantern" || n == "shroomlight" || n == "beacon" ||
        n == "lit_pumpkin" || n == "campfire" || n == "lit_redstone_lamp" || n == "lava" || n == "flowing_lava" ||
        has(n, "froglight"))
        return 15;
    return 0;
}

}  // namespace

vector<Drop> lootFor(const string& type, int looting, bool burning, mt19937& rng) {
    looting = max(0, min(looting, 3));
    vector<Drop> out;
    const auto add = [&](const char* item, int lo, int hi) {
        const int n = pick(rng, lo, hi + looting);
        if (n > 0) out.push_back({string("minecraft:") + item, n});
    };
    if (type == "minecraft:pig") add(burning ? "cooked_porkchop" : "porkchop", 1, 3);
    else if (type == "minecraft:cow") { add("leather", 0, 2); add(burning ? "cooked_beef" : "beef", 1, 3); }
    else if (type == "minecraft:sheep") {
        add(burning ? "cooked_mutton" : "mutton", 1, 2);
        out.push_back({"minecraft:white_wool", 1});          // all server sheep are white and unsheared
    } else if (type == "minecraft:chicken") { add("feather", 0, 2); add(burning ? "cooked_chicken" : "chicken", 1, 1); }
    else if (type == "minecraft:zombie") add("rotten_flesh", 0, 2);
    else if (type == "minecraft:skeleton") { add("arrow", 0, 2); add("bone", 0, 2); }
    else if (type == "minecraft:spider") { add("string", 0, 2); add("spider_eye", 0, 1); }
    else if (type == "minecraft:creeper") add("gunpowder", 0, 2);
    return out;
}

int experienceFor(const string& type, mt19937& rng) {
    if (resolveType(type).empty()) return 0;
    return isHostile(type) ? 5 : pick(rng, 1, 3);
}

vector<string> typesFor(int biome) {
    const string pig = "minecraft:pig", cow = "minecraft:cow", sheep = "minecraft:sheep", chicken = "minecraft:chicken";
    // plains, forests, birch, dark forest, taigas, hills, savannas, swamp
    if (in(biome, {1, 129, 4, 132, 18, 27, 28, 155, 156, 29, 157, 5, 19, 133, 32, 33, 160, 161, 3, 20, 34, 131, 162,
                   35, 36, 163, 164, 6, 134}))
        return {pig, cow, sheep, chicken};
    if (in(biome, {21, 22, 23, 149, 151, 168, 169})) return {chicken, pig, cow};    // jungles
    if (biome == 186) return {sheep};                                               // meadow
    if (biome == 192) return {pig, sheep};                                          // cherry grove
    return {};
}

int lightAt(const SpawnWorld& world, int32_t x, int32_t y, int32_t z) {
    int sky = 15;
    const int32_t top = world.scanTop(x, z);
    for (int32_t at = y; at <= top && sky > 0; at++) {
        if (world.w.top(x, at, z) <= 0) continue;
        const string n = world.block(x, at, z);
        if (has(n, "glass")) continue;
        if (has(n, "leaves")) sky -= 1;
        else sky = 0;
    }
    const bool night = world.dayTime >= 13000 && world.dayTime < 23000;
    int light = max(0, night ? sky - 11 : sky);
    if (light >= 7) return light;
    for (int dx = -4; dx <= 4; dx++)
        for (int dz = -4; dz <= 4; dz++)
            for (int dy = -1; dy <= 3; dy++) {
                const int e = emittedLight(world.block(x + dx, y + dy, z + dz));
                if (e) light = max(light, e - abs(dx) - abs(dy) - abs(dz));
            }
    return light;
}

bool canSpawnOn(const SpawnWorld& world, const string& type, int32_t x, int32_t groundY, int32_t z) {
    const string ground = world.block(x, groundY, z);
    if (ground != "minecraft:grass_block" && ground != "minecraft:grass") return false;     // farm animals: grass only
    const vector<string> types = typesFor(world.biome(x, groundY + 1, z));
    if (std::find(types.begin(), types.end(), type) == types.end()) return false;
    const float feet = float(groundY) + 1.0f;
    float height = 0;
    if (world.w.liquid && world.w.liquid(x, groundY + 1, z, height) != Liquid::None) return false;
    if (!fits(world.w, type, float(x) + 0.5f, feet, float(z) + 0.5f)) return false;
    return lightAt(world, x, groundY + 1, z) >= 7;
}

int naturalSpawn(const SpawnWorld& world, const vector<PlayerSpot>& players,
                 const function<bool(int32_t, int32_t)>& held, const SpawnRules& rules, mt19937& rng) {
    if (players.empty()) return 0;
    int natural = 0;
    for (const auto& [id, m] : all()) natural += m.natural && m.dimension == rules.dimension;
    const auto room = [&] { return natural < rules.cap && int(all().size()) < rules.maxMobs; };
    int spawned = 0;

    const auto tryAt = [&](const string& wanted, int32_t x, int32_t z, string& type) {
        if (!held(x >> 4, z >> 4)) return false;
        for (const PlayerSpot& p : players)                                      // never right next to a player
            if (hypot(float(x) + 0.5f - p.x, float(z) + 0.5f - p.z) < 24.0f) return false;
        int32_t y = world.scanTop(x, z);
        float height = 0;
        while (y >= world.w.minY && world.w.top(x, y, z) <= 0 &&
               !(world.w.liquid && world.w.liquid(x, y, z, height) != Liquid::None))
            y--;
        if (y < world.w.minY) return false;
        type = wanted;
        if (type.empty()) {
            const vector<string> types = typesFor(world.biome(x, y + 1, z));
            if (types.empty()) return false;
            type = types[size_t(pick(rng, 0, int(types.size()) - 1))];
        }
        if (!canSpawnOn(world, type, x, y, z)) return false;
        int nearby = 0;
        for (const auto& [id, m] : all())
            nearby += m.natural && m.dimension == rules.dimension && hypot(m.x - float(x), m.z - float(z)) < 32.0f;
        if (nearby >= 8) return false;
        const int64_t id = spawn(type, rules.dimension, float(x) + 0.5f, float(y) + 1.0f, float(z) + 0.5f,
                                 float(pick(rng, -180, 179)), rules.maxMobs);
        if (!id) return false;
        find(id)->natural = true;
        natural++;
        spawned++;
        return true;
    };

    for (int i = 0; i < rules.attempts && room() && !spawned; i++) {
        const PlayerSpot& p = players[size_t(pick(rng, 0, int(players.size()) - 1))];
        const float angle = float(pick(rng, 0, 359)) * 3.14159265f / 180.0f, dist = float(pick(rng, 24, 64));
        const int32_t x = int32_t(floorf(p.x + cosf(angle) * dist)), z = int32_t(floorf(p.z + sinf(angle) * dist));
        string type, unused;
        if (!tryAt("", x, z, type)) continue;
        const int herd = pick(rng, 2, 4);                                        // the rest of the group
        for (int k = 0; k < 8 && spawned < herd && room(); k++)
            tryAt(type, x + pick(rng, -3, 3), z + pick(rng, -3, 3), unused);
    }
    return spawned;
}

bool shouldDespawn(Mob& m, float nearest, bool held, int distance, mt19937& rng) {
    if (!m.natural || m.deadTicks > 0) return false;
    const bool tooFar = nearest < 0 || nearest > float(distance);
    if (tooFar || !held) {
        m.farTicks += 20;
        return m.farTicks >= (tooFar && held ? 100 : 600);
    }
    m.farTicks = 0;
    if (nearest <= 40.0f) { m.idleTicks = 0; return false; }
    m.idleTicks += 20;
    return m.idleTicks > 600 && pick(rng, 0, 39) == 0;
}

}  // namespace mobs
