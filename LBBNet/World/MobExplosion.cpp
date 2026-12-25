#include "MobExplosion.h"
#include "MobCombat.h"
#include "BlockCollision.h"
#include "Dimension.h"
#include "Gravity.h"
#include "ImportedWorld.h"
#include "ItemEntities.h"
#include "WorldEdits.h"
#include "../Packets/BlockDrops.h"
#include "../Packets/BlockHash.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../Server/Protection.h"
#include "../Server/Survival.h"
#include "../Server/ToolRules.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <random>

using namespace std;

namespace mobs {
namespace {

constexpr float kPower = 3.0f;

// The share of the lines from the blast to the body that no block interrupts.
float exposureOf(const MobWorld& w, float x, float y, float z, float tx, float feet, float tz, float height) {
    int seen = 0, total = 0;
    for (float up : {0.1f, height * 0.5f, height * 0.9f})
        for (float side : {-0.25f, 0.25f}) {
            total++;
            seen += canSee(w, x, y, z, tx + side, feet + up, tz - side);
        }
    return float(seen) / float(total);
}

// Containers, decorations, liquids and very hard blocks survive, so nothing with contents is ever lost.
bool breakable(const string& name) {
    if (name == "minecraft:air" || name.find("water") != string::npos || name.find("lava") != string::npos) return false;
    for (const char* part : {"bedrock", "barrier", "command_block", "structure_", "jigsaw", "portal", "reinforced_deepslate",
                             "border_block", "allow", "deny", "_door", "bed", "double_plant"})   // two-part blocks stay whole
        if (name.find(part) != string::npos) return false;
    if (protect::classifyBlockUse(name) != protect::BlockUse::None) return false;
    const float hardness = toolrules::blockInfo(name).hardness;
    return hardness >= 0 && hardness < 20.0f;
}

}  // namespace

float explosionDamage(float distance, float power, float exposure, int difficulty) {
    const float radius = power * 2;
    if (difficulty <= 0 || !(distance < radius)) return 0;
    const float impact = (1.0f - distance / radius) * exposure;
    if (impact <= 0) return 0;
    const float normal = floorf((impact * impact + impact) / 2 * 7 * radius + 1);
    return difficulty == 1 ? min(normal / 2 + 1, normal) : difficulty >= 3 ? normal * 1.5f : normal;
}

bool explosionsBreakBlocks() {
    int64_t rule = 1;
    if (importedWorldActive() && importedLevelInt("mobgriefing", rule) && rule == 0) return false;
    return !protect::enabled();
}

int explode(int dimension, float x, float y, float z, int64_t source) {
    static mt19937 rng{random_device{}()};
    DimensionScope scope(dimension);
    const MobWorld world = realWorld();
    const int difficulty = survival::difficulty();

    // Damage first: the blocks still shield whoever stands behind them.
    forEachClient([&](ClientState& c) {
        if (c.dimension != dimension || !survival::canTakeDamage(c)) return;
        const float feet = c.posY - 1.62f, dx = c.posX - x, dy = feet - y, dz = c.posZ - z;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d >= kPower * 2) return;
        const float amount = explosionDamage(d, kPower, exposureOf(world, x, y, z, c.posX, feet, c.posZ, 1.8f), difficulty);
        if (amount > 0 && survival::hurtByMob(c, survival::Cause::Explosion, amount, "minecraft:creeper") > 0 && !c.vit.dead)
            survival::knockBackAlong(c, dx, dz, 0.8f * (1.0f - d / (kPower * 2)));
    });
    vector<int64_t> inRange;
    for (const auto& [id, m] : all())
        if (id != source && m.dimension == dimension && hypot(hypot(m.x - x, m.y - y), m.z - z) < kPower * 2) inRange.push_back(id);
    for (int64_t id : inRange) {
        Mob& m = *find(id);
        const float d = hypot(hypot(m.x - x, m.y - y), m.z - z);
        attack(m, explosionDamage(d, kPower, exposureOf(world, x, y, z, m.x, m.y, m.z, sizeOf(m.type).height), 2), x, z, 0.5f);
    }

    int broken = 0;
    if (explosionsBreakBlocks()) {
        const int32_t air = computeBlockHash("minecraft:air", {});
        const int32_t cx = int32_t(floorf(x)), cy = int32_t(floorf(y)), cz = int32_t(floorf(z));
        uniform_int_distribution<int> roll(0, 99);
        vector<array<int32_t, 3>> removed;
        beginEditBatch();
        for (int dx = -3; dx <= 3; dx++)
            for (int dy = -3; dy <= 3; dy++)
                for (int dz = -3; dz <= 3; dz++) {
                    const int32_t bx = cx + dx, by = cy + dy, bz = cz + dz;
                    const float d = sqrtf(float(dx * dx + dy * dy + dz * dz));
                    if (by < dimensionMinY() || by > dimensionMaxY() || d > 2.2f + float(roll(rng)) / 100.0f) continue;
                    // A column the map does not have must not get edits.
                    if (importedWorldActive() && dimension == kOverworld && importedTopSubChunk(bx >> 4, bz >> 4) < -4) continue;
                    const string name = trueBlockAt(bx, by, bz);
                    if (!breakable(name)) continue;
                    const int32_t hash = trueBlockHashAt(bx, by, bz);
                    recordBlockEdit(bx, by, bz, "minecraft:air");
                    queueUpdateBlockForViewers(bx, by, bz, air);
                    removed.push_back({bx, by, bz});
                    broken++;
                    if (roll(rng) >= 33) continue;                  // about a third of the blocks drop
                    vector<BlockDrop> drops;
                    blockDrops(name, hash, drops, nullptr);
                    for (const BlockDrop& drop : drops) {
                        ResolvedItem item;
                        if (!resolveItemName(drop.item, 0, item)) continue;
                        ClientState::ItemStackSlot stack;
                        stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
                        stack.nbt = item.nbt; stack.count = uint16_t(drop.count);
                        spawnBlockDrop(stack, bx, by, bz);
                    }
                }
        endEditBatch();
        for (const auto& at : removed) gravityCheckAround(at[0], at[1], at[2]);
        flushQueuedUpdateBlocks();
    }

    playSoundAt("random.explode", x, y, z, 2.0f, 1.0f);
    vector<uint8_t> p;
    writeVarInt(p, 25);                 // LevelEvent
    writeZigZag32(p, 2025);             // explosion particles
    writeFloat(p, x); writeFloat(p, y); writeFloat(p, z);
    writeZigZag32(p, 0);
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.dimension != dimension) return;
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
    cout << "[Mobs] creeper exploded at " << x << " " << y << " " << z << ", " << broken << " block(s) broken\n";
    return broken;
}

}  // namespace mobs
