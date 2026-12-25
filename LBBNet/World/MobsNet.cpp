// The server side of Mobs: who is sent which mob. Kept apart from Mobs.cpp so that the list and the packets can be
// tested without the networking code. It runs from the main loop (not the game tick), so joining players still see the
// mobs while the clock is frozen (/tick freeze).
#include "../Server/Effects.h"
#include "Mobs.h"
#include "MobPhysics.h"
#include "MobPath.h"
#include "MobRules.h"
#include "MobCombat.h"
#include "MobExplosion.h"
#include "Projectiles.h"
#include "Dimension.h"
#include "ExperienceOrbs.h"
#include "ImportedWorld.h"
#include "ItemEntities.h"
#include "Openables.h"
#include "WorldEdits.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/GameMode.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/ItemStackIO.h"
#include "../Server/Survival.h"
#include "../Server/ItemRules.h"
#include "../Server/ToolRules.h"
#include "../Server/ToolUse.h"
#include "../Server/Tick.h"
#include "../../LBNet/Server/Server.h"
#include "../../Config/Config.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <tuple>

using namespace std;

namespace mobs {
namespace {

// A skeleton is shown holding its bow.
void sendEquipment(ClientState& c, const Mob& m) {
    ResolvedItem item;
    if (m.type != "minecraft:skeleton" || !resolveItemName("minecraft:bow", 0, item)) return;
    ClientState::ItemStackSlot bow;
    bow.name = item.name; bow.aux = item.aux; bow.nbt = item.nbt; bow.count = 1;
    vector<uint8_t> p;
    writeVarInt(p, 31);                                  // MobEquipment (as MapEntities.cpp)
    writeVarInt64(p, uint64_t(m.id));
    writeStackDescriptor(p, bow);
    writeUByte(p, 0); writeUByte(p, 0); writeUByte(p, 0);
    queueGamePacket(c, p);
}

void shootArrow(const Mob& m, const ClientState& target, int difficulty, mt19937& rng) {
    projectiles::Launch l;
    l.dimension = m.dimension;
    l.x = m.x; l.y = m.y + 1.55f; l.z = m.z;
    const float dx = target.posX - l.x, dy = target.posY - 0.5f - l.y, dz = target.posZ - l.z;
    constexpr float kSpeed = 1.6f;
    const float ticks = sqrtf(dx * dx + dz * dz) / kSpeed, length = max(0.1f, sqrtf(dx * dx + dy * dy + dz * dz));
    normal_distribution<float> spread(0.0f, 0.0075f * float(14 - 4 * difficulty));
    l.vx = (dx / length + spread(rng) * 0.3f) * kSpeed;
    l.vz = (dz / length + spread(rng) * 0.3f) * kSpeed;
    l.vy = (dy / length + spread(rng) * 0.3f) * kSpeed + 0.025f * ticks;     // makes up for gravity
    l.ownerEntityId = m.id;
    l.mobType = m.type;
    l.baseDamage = difficulty == 1 ? 1.5f : difficulty == 2 ? 2.0f : 2.75f;
    l.pickup = 0;
    l.item.name = "minecraft:arrow";
    l.item.count = 1;
    projectiles::launch(l);
    playSoundAt("random.bow", m.x, m.y + 1.5f, m.z, 1.0f, 1.0f);
}

int32_t columnTop(int32_t x, int32_t z) {
    if (!importedWorldActive()) return int32_t(128);
    const int top = importedTopSubChunk(x >> 4, z >> 4);
    // Players may have built above the map's own blocks.
    return top < -4 ? min(dimensionMaxY(), 128) : min(dimensionMaxY(), top * 16 + 31);
}

}  // namespace

void tickViewers() {
    using Clock = chrono::steady_clock;
    static Clock::time_point last;
    const auto now = Clock::now();
    if (now - last < chrono::milliseconds(50)) return;
    last = now;

    vector<Viewer> viewers;
    map<int64_t, ClientState*> players;
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.entityId == 0) return;
        viewers.push_back({c.entityId, c.dimension, &c.sentChunks});
        players[c.entityId] = &c;
    });

    set<ClientState*> touched;
    sync(viewers, getConfig().mobUpdatesPerTick, [&](int64_t viewer, const Mob* mob, int64_t id) {
        ClientState* c = players.at(viewer);
        queueGamePacket(*c, mob ? addPacket(*mob) : removePacket(id));
        if (mob) sendEquipment(*c, *mob);
        touched.insert(c);
    });
    for (ClientState* c : touched) flushGamePackets(serverSocket, c->addr, *c);
}

namespace {

// A dead mob's items and experience, once. The caller has the mob's dimension in scope.
void dropLoot(Mob& m, mt19937& rng) {
    if (m.looted) return;
    m.looted = true;
    for (const Drop& d : lootFor(m.type, m.lootingLevel, m.burning, rng)) {
        ResolvedItem item;
        if (!resolveItemName(d.item, 0, item)) { cout << "[Mobs] unknown drop item " << d.item << "; skipped\n"; continue; }
        ClientState::ItemStackSlot stack;
        stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
        stack.nbt = item.nbt; stack.count = uint16_t(d.count);
        spawnDroppedItem(stack, m.x, m.y + 0.3f, m.z, 0, 0.2f, 0, 500);
    }
    if (m.playerHurtTicks > 0) orbs::spawn(m.dimension, m.x, m.y + 0.5f, m.z, experienceFor(m.type, rng));
}

// Doors are only shown opening: the world's own block is not changed, so nothing is saved and protection is not
// touched. The door is shown as it really is again once no mob is at it.
map<tuple<int, int32_t, int32_t, int32_t>, int> g_openDoors;    // dimension, x, y, z -> ticks left

void showBlock(const vector<ClientState*>& players, int dimension, int32_t x, int32_t y, int32_t z, int32_t hash) {
    for (ClientState* c : players)
        if (c->dimension == dimension && c->sentChunks.count({x >> 4, z >> 4})) sendUpdateBlockTo(*c, x, y, z, hash);
}

void openDoorsAt(const vector<ClientState*>& players, const Mob& m, float px, float pz) {
    const int32_t x = int32_t(floorf(px)), z = int32_t(floorf(pz)), feet = int32_t(floorf(m.y + 0.01f));
    if (fabs(float(x) + 0.5f - m.x) > 1.2f || fabs(float(z) + 0.5f - m.z) > 1.2f) return;   // not there yet
    for (int32_t y = feet; y <= feet + 1; y++) {
        const string name = trueBlockAt(x, y, z);
        DoorState d;
        bool reallyOpen = false;
        if (!doorState(name, trueBlockHashAt(x, y, z), d) || !d.openable ||
            !openables::doorOpenAt(x, y, z, reallyOpen) || reallyOpen) continue;
        const auto key = make_tuple(m.dimension, x, y, z);
        if (!g_openDoors.count(key)) {
            showBlock(players, m.dimension, x, y, z, d.openHash);
            if (y == feet)
                playSoundAt(openables::soundName(name, true), float(x) + 0.5f, float(y), float(z) + 0.5f, 1.0f, 1.0f);
        }
        g_openDoors[key] = 20;
    }
}

void closeDoors(const vector<ClientState*>& players) {
    for (auto it = g_openDoors.begin(); it != g_openDoors.end();) {
        const auto [dimension, x, y, z] = it->first;
        bool busy = false;
        for (const auto& [id, m] : all())
            busy = busy || (m.dimension == dimension && fabs(m.x - float(x) - 0.5f) < 1.2f &&
                            fabs(m.z - float(z) - 0.5f) < 1.2f && fabs(m.y - float(y)) < 2.0f && !m.path.empty());
        if (busy || --it->second > 0) { ++it; continue; }
        DimensionScope scope(dimension);
        showBlock(players, dimension, x, y, z, trueBlockHashAt(x, y, z));
        // No sound for the upper half, a door that has gone, or one a player has really opened meanwhile.
        bool reallyOpen = false;
        int32_t otherY = y;
        const bool upperHalf = openables::otherHalf(x, y, z, otherY) && otherY < y;
        if (!upperHalf && openables::doorOpenAt(x, y, z, reallyOpen) && !reallyOpen)
            playSoundAt(openables::soundName(trueBlockAt(x, y, z), false), float(x) + 0.5f, float(y), float(z) + 0.5f, 1.0f, 1.0f);
        it = g_openDoors.erase(it);
    }
}

// Gives a mob with a goal or a player to follow a path to it, within this tick's search budget.
void steer(Mob& m, const vector<ClientState*>& players, const MobWorld& w, int& searches) {
    if (m.deadTicks > 0 || m.panicTicks > 0 || (!m.follow && !m.hasGoal)) return;
    if (m.follow) {
        const ClientState* target = nullptr;
        for (const ClientState* c : players)
            if (c->entityId == m.follow && c->dimension == m.dimension && !c->vit.dead) target = c;
        if (!target) { m.follow = 0; m.path.clear(); m.pathAt = 0; return; }
        const Mob::Point at{target->posX, target->posY - 1.62f, target->posZ};
        if (hypot(at.x - m.x, at.z - m.z) < 2.5f && fabs(at.y - m.y) < 1.6f) { m.path.clear(); m.pathAt = 0; return; }
        if (!m.path.empty() && hypot(at.x - m.goal.x, at.z - m.goal.z) < 1.5f) return;
        m.goal = at;
    } else {
        if (!m.path.empty()) return;
        if (hypot(m.goal.x - m.x, m.goal.z - m.z) < 1.0f && fabs(m.goal.y - m.y) < 1.6f) { m.hasGoal = false; return; }
    }
    if (m.repathTicks > 0 || searches <= 0 || (!m.onGround && m.path.empty())) return;
    searches--;
    m.repathTicks = 20;
    const PathResult r = findPath(w, m.type, {m.x, m.y, m.z}, m.goal,
                                  getConfig().mobPathMaxNodes, getConfig().mobPathMaxLength);
    // A goal is given up after 3 searches without a way, or after 9 parts of a long way.
    if (m.hasGoal) {
        m.goalFails += r.points.empty() ? 3 : 1;
        if (m.goalFails >= 9 && !r.reached) {
            cout << "[Mobs] #" << m.id << " gave up: no way to its goal within the path limits\n";
            m.hasGoal = false;
            return;
        }
    }
    if (r.points.empty()) { m.repathTicks = 40; return; }
    m.path = r.points;
    m.pathAt = 0;
    m.stuckTicks = 0;
    m.bestDistance = 1e9f;
}

// One natural spawning round in the Overworld (farm animals live nowhere else).
void spawnNaturally(const vector<ClientState*>& players, mt19937& rng) {
    const ServerConfig& cfg = getConfig();
    vector<PlayerSpot> spots;
    for (const ClientState* c : players)
        if (c->dimension == kOverworld && c->gameMode != gm::Spectator) spots.push_back({c->posX, c->posZ});
    if (spots.empty()) return;
    DimensionScope scope(kOverworld);
    SpawnWorld s;
    s.w = realWorld();
    s.block = [](int32_t x, int32_t y, int32_t z) { return trueBlockAt(x, y, z); };
    s.biome = [](int32_t x, int32_t y, int32_t z) { return importedWorldActive() ? importedBiomeAt(x, y, z) : 1; };
    s.scanTop = [](int32_t x, int32_t z) {
        if (!importedWorldActive()) return int32_t(128);
        const int top = importedTopSubChunk(x >> 4, z >> 4);
        return top < -4 ? dimensionMinY() - 1 : min(dimensionMaxY(), top * 16 + 31);     // 16 more for building
    };
    s.dayTime = ticking::dayTime();
    SpawnRules rules;
    rules.cap = cfg.naturalMobCap;
    rules.maxMobs = cfg.maxMobs;
    try {
        const int n = naturalSpawn(s, spots, [&](int32_t cx, int32_t cz) {
            for (const ClientState* c : players)
                if (c->dimension == kOverworld && c->sentChunks.count({cx, cz})) return true;
            return false;
        }, rules, rng);
        if (n) cout << "[Mobs] " << n << " mob(s) appeared naturally (" << all().size() << " in total)\n";
    } catch (const exception& e) {
        cout << "[Mobs] natural spawning failed here (" << e.what() << ")\n";
    }
}

}  // namespace

void tick() {
    static mt19937 rng{random_device{}()};
    static uint32_t counter = 0;
    counter++;

    vector<ClientState*> players;
    forEachClient([&](ClientState& c) { if (c.spawned && c.entityId != 0) players.push_back(&c); });
    auto held = [&](int dimension, int32_t cx, int32_t cz) {
        for (const ClientState* c : players)
            if (c->dimension == dimension && c->sentChunks.count({cx, cz})) return true;
        return false;
    };
    const auto heldAt = [&](const Mob& m) {
        return held(m.dimension, int32_t(floorf(m.x)) >> 4, int32_t(floorf(m.z)) >> 4);
    };

    if (getConfig().naturalSpawning && counter % 100 == 0) spawnNaturally(players, rng);
    closeDoors(players);
    if (all().empty()) return;

    const int difficulty = survival::difficulty();
    vector<Target> targets;
    for (const ClientState* c : players)
        if (survival::canTakeDamage(*c)) targets.push_back({c->entityId, c->posX, c->posY - 1.62f, c->posZ, c->dimension});

    vector<int64_t> gone, dead;
    for (const auto& [id, m] : all()) {
        // Peaceful: no hostile mobs exist, as in vanilla.
        if (difficulty == 0 && isHostile(m.type)) { gone.push_back(id); continue; }
        // A dying mob nobody is near does not wait for its animation.
        if (m.deadTicks > 0 && !heldAt(m)) { dead.push_back(id); continue; }
        if (counter % 20 != 0 || !m.natural) continue;
        float nearest = -1;
        for (const ClientState* c : players) {
            if (c->dimension != m.dimension) continue;
            const float d = hypot(c->posX - m.x, c->posZ - m.z);
            if (nearest < 0 || d < nearest) nearest = d;
        }
        if (shouldDespawn(*find(id), nearest, heldAt(m), getConfig().mobDespawnDistance, rng)) gone.push_back(id);
    }
    for (int64_t id : dead) {
        Mob* m = find(id);
        DimensionScope scope(m->dimension);
        dropLoot(*m, rng);
        remove(id);
    }
    for (int64_t id : gone) remove(id);
    if (difficulty == 0 && !gone.empty()) cout << "[Mobs] peaceful difficulty: hostile mobs were removed\n";

    // Only mobs in chunks some player holds move; the others wait where they are.
    const vector<int64_t> batch = nextBatch(getConfig().mobPhysicsPerTick, heldAt);

    int searches = getConfig().mobPathSearchesPerTick;
    set<ClientState*> touched;
    for (int64_t id : batch) {
        Mob* m = find(id);
        if (!m) continue;
        const int dimension = m->dimension;
        DimensionScope scope(dimension);
        const auto restrict = [&](MobWorld w) {
            const auto inMap = w.canEnter;
            w.canEnter = [&held, inMap, dimension](int32_t x, int32_t z) { return inMap(x, z) && held(dimension, x >> 4, z >> 4); };
            return w;
        };
        try {
            const bool hostile = isHostile(m->type);
            const MobWorld doors = restrict(realWorld(getConfig().mobOpenDoors && !hostile));    // hostiles open no doors
            const MobWorld w = restrict(realWorld());
            if (hostile) {
                CombatWorld c;
                c.w = w;
                c.block = [](int32_t x, int32_t y, int32_t z) { return trueBlockAt(x, y, z); };
                c.scanTop = columnTop;
                c.difficulty = difficulty;
                const int32_t time = ticking::dayTime();
                c.day = dimension == kOverworld && (time < 12500 || time > 23500);
                c.pathNodes = getConfig().mobPathMaxNodes;
                c.pathLength = getConfig().mobPathMaxLength;
                const Action act = think(*m, c, targets, searches, rng);
                ClientState* victim = nullptr;
                for (ClientState* p : players)
                    if (p->entityId == act.target) victim = p;
                if (act.explode) {
                    const float x = m->x, y = m->y + 0.9f, z = m->z;
                    remove(id);
                    explode(dimension, x, y, z, id);
                    continue;
                }
                if (victim && act.melee) {
                    const vector<uint8_t> swing = eventPacket(id, 4);
                    for (ClientState* p : players)
                        if (isShown(p->entityId, id)) { queueGamePacket(*p, swing); touched.insert(p); }
                    if (survival::hurtByMob(*victim, survival::Cause::MobAttack, effects::meleeDamage(m->effects, meleeDamage(m->type, difficulty)), m->type) > 0 &&
                        !victim->vit.dead)
                        survival::knockBackAlong(*victim, victim->posX - m->x, victim->posZ - m->z, 0.4f);
                }
                if (victim && act.shoot) shootArrow(*m, *victim, difficulty, rng);
                if (m->fuse == 1) playSoundAt("random.fuse", m->x, m->y, m->z, 1.0f, 0.5f);
            }
            if (!hostile || !m->target) steer(*m, players, doors, searches);
            // Through doors while on a path, or to finish leaving a doorway the path ended in.
            const bool through = !m->path.empty() ||
                (!fits(w, m->type, m->x, m->y, m->z) && fits(doors, m->type, m->x, m->y, m->z));
            if (!step(*m, through ? doors : w, rng, getConfig().mobWander)) {
                cout << "[Mobs] #" << id << (m->health <= 0 ? " died" : " fell out of the world and was removed") << "\n";
                if (m->health <= 0) dropLoot(*m, rng);
                remove(id);
                continue;
            }
            if (through) {
                openDoorsAt(players, *m, m->x, m->z);
                if (m->pathAt < m->path.size()) openDoorsAt(players, *m, m->path[m->pathAt].x, m->path[m->pathAt].z);
            }
            if (m->events & kDeath) { dropLoot(*m, rng); touch(); }
        } catch (const exception& e) {
            cout << "[Mobs] #" << id << " could not be moved (" << e.what() << "); removed\n";
            remove(id);
            continue;
        }
        if (stateFlags(*m) != m->sentFlags) {
            m->sentFlags = stateFlags(*m);
            const vector<uint8_t> data = dataPacket(*m);
            for (ClientState* c : players)
                if (c->dimension == dimension && isShown(c->entityId, id)) { queueGamePacket(*c, data); touched.insert(c); }
        }
        if (m->events) {
            for (unsigned event : {kHurt, kDeath, kAmbient, kStep}) {
                if (!(m->events & event)) continue;
                if (event == kHurt || event == kDeath) {
                    const vector<uint8_t> anim = eventPacket(id, event == kHurt ? 2 : 3);
                    for (ClientState* c : players)
                        if (c->dimension == dimension && isShown(c->entityId, id)) { queueGamePacket(*c, anim); touched.insert(c); }
                }
                playSoundAt(soundFor(m->type, event), m->x, m->y, m->z, event == kStep ? 0.3f : 1.0f, 1.0f);
            }
            m->events = 0;
        }
        if (fabs(m->x - m->sentX) < 0.005f && fabs(m->y - m->sentY) < 0.005f && fabs(m->z - m->sentZ) < 0.005f &&
            fabs(m->yaw - m->sentYaw) < 1.0f && fabs(m->headYaw - m->sentHeadYaw) < 1.0f) continue;
        m->sentX = m->x; m->sentY = m->y; m->sentZ = m->z; m->sentYaw = m->yaw; m->sentHeadYaw = m->headYaw;
        const vector<uint8_t> packet = movePacket(*m);
        for (ClientState* c : players)
            if (c->dimension == dimension && isShown(c->entityId, id)) { queueGamePacket(*c, packet); touched.insert(c); }
    }
    for (ClientState* c : touched) flushGamePackets(serverSocket, c->addr, *c);
}

bool playerAttack(ClientState& attacker, uint64_t entityId) {
    Mob* m = find(int64_t(entityId));
    if (!m) return false;
    if (!attacker.spawned || attacker.vit.dead || attacker.gameMode == gm::Spectator || attacker.dimension != m->dimension ||
        ticking::frozen()) return true;
    const float dx = m->x - attacker.posX, dz = m->z - attacker.posZ, dy = m->y + sizeOf(m->type).height / 2 - attacker.posY;
    if (dx * dx + dy * dy + dz * dz > 6.0f * 6.0f) return true;

    const int slot = attacker.selectedHotbarSlot < 9 ? attacker.selectedHotbarSlot : 0;
    const ClientState::ItemStackSlot held = attacker.mainInventory[slot];
    float amount = effects::meleeDamage(attacker.effects, held.count ? survival::weaponDamage(held.name) : 1.0f);
    amount += 1.25f * float(toolrules::enchantLevel(held, 9));                                             // Sharpness
    const auto is = [&](const char* t) { return m->type.find(t) != string::npos; };
    if (is("zombie") || is("skeleton") || is("drowned") || is("husk")) amount += 2.5f * float(toolrules::enchantLevel(held, 10));   // Smite
    if (is("spider") || is("silverfish") || is("endermite")) amount += 2.5f * float(toolrules::enchantLevel(held, 11));             // Bane
    if (attacker.vit.fallDistance > 0.0f) {                      // critical hit, as against players
        amount = amount * 1.5f + 0.5f * float(toolrules::enchantLevel(held, 39)) * attacker.vit.fallDistance;       // Density
    }
    const int extra = toolrules::enchantLevel(held, toolrules::kKnockback) + (attacker.isSprinting ? 1 : 0);
    if (!attack(*m, amount, attacker.posX, attacker.posZ, 0.3f + 0.15f * float(extra < 5 ? extra : 5))) return true;
    if (const int flames = toolrules::enchantLevel(held, 13)) m->fireTicks = max(m->fireTicks, 80 * flames);      // Fire Aspect
    constexpr int kLooting = 14;                                // Bedrock enchantment id
    m->provokedBy = attacker.entityId;                          // a hostile mob turns on whoever hit it
    m->playerHurtTicks = 100;                                   // a death within 5 s counts as the player's kill
    m->lootingLevel = held.count ? toolrules::enchantLevel(held, kLooting) : 0;
    if (held.count) tooluse::wearHeld(attacker, toolrules::attackWear(held.name));
    return true;
}

}  // namespace mobs
