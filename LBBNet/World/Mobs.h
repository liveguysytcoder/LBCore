#pragma once
// The base mob system: a list of mobs (id, type, position, dimension) and the record of which player has been sent which
// mob. Movement is in MobPhysics, paths in MobPath, drops and natural spawning in MobRules, hostile behaviour in
// MobCombat, explosions in MobExplosion, saving in MobSave. Mobs.cpp has no networking (so tools/test_mobs.cpp can test it);
// MobsNet.cpp connects it to the players.
#include "../Server/StatusEffect.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mobs {

constexpr int64_t kIdBase = 5000000;    // players 2+, falling blocks 100000+, items 1000000+, projectiles 4000000+

constexpr unsigned kHurt = 1, kDeath = 2, kAmbient = 4, kStep = 8;

struct Mob {
    int64_t id = 0;                     // unique and runtime id on the wire; never reused while the server runs
    std::string type;                   // "minecraft:pig"
    int dimension = 0;                  // World/Dimension.h
    float x = 0, y = 0, z = 0;          // feet
    float yaw = 0;
    // movement (MobPhysics.cpp)
    float headYaw = 0, vy = 0, targetYaw = 0, headOffset = 0;
    bool onGround = false;
    int walkTicks = 0, thinkTicks = 20;
    // health and behaviour
    float health = 10, kx = 0, kz = 0, fallDistance = 0, stepDistance = 0;
    int hurtTicks = 0, panicTicks = 0, deadTicks = 0, ambientTicks = 100;
    unsigned events = 0;                // kHurt | kDeath | kAmbient | kStep, waiting to be sent
    // what the players were last told
    float sentX = 0, sentY = 0, sentZ = 0, sentYaw = 0, sentHeadYaw = 0;
    // pathfinding (MobPath.h): the waypoints being walked and where the mob wants to get to
    struct Point { float x, y, z; };
    std::vector<Point> path;
    size_t pathAt = 0;
    int stuckTicks = 0, repathTicks = 0, goalFails = 0;
    float bestDistance = 1e9f;
    bool hasGoal = false;
    Point goal{0, 0, 0};
    int64_t follow = 0;                 // player entity id, 0 = nobody
    // death: who gets experience, what drops
    int playerHurtTicks = 0, lootingLevel = 0;
    bool burning = false, looted = false;
    // natural spawning: only these despawn
    bool natural = false;
    int farTicks = 0, idleTicks = 0;
    // custom name (from the map or the save); empty: the client shows the type's own name
    std::string name;
    bool nameVisible = false;
    std::vector<StatusEffect> effects;  // from splash / lingering potions (Server/Effects.h); not saved
    // hostile behaviour (MobCombat.cpp)
    int64_t target = 0;                 // player entity id being hunted, 0 = nobody
    int64_t provokedBy = 0;             // player who hit it last
    int attackTicks = 0, fuse = 0, fireTicks = 0, unseenTicks = 0;
    bool climbing = false, bright = false;     // bright: open daylight, looked at every half second
    int sunTicks = 0;
    uint64_t sentFlags = (uint64_t(1) << 48) | (uint64_t(1) << 49);   // stateFlags() the players were last told
};

struct Size { float width, height; };
bool isHostile(const std::string& type);
std::string displayName(const std::string& type);       // "Zombie"; unknown types: the identifier without "minecraft:"
uint64_t stateFlags(const Mob& m);                      // actor flags that change: on fire, fuse lit, climbing
std::vector<uint8_t> dataPacket(const Mob& m);          // SetActorData with the flags
Size sizeOf(const std::string& type);
float maxHealthOf(const std::string& type);
// Bedrock sound name for one of the event bits above.
std::string soundFor(const std::string& type, unsigned event);
// Hurts a mob: health, half a second of invulnerability, panic; death starts its one-second death animation.
// False when nothing happened (already dying, still invulnerable, no damage).
bool damage(Mob& m, float amount);
// Damage from something standing at (fromX, fromZ): also knocks the mob back and makes it flee that way.
bool attack(Mob& m, float amount, float fromX, float fromZ, float strength);
std::vector<uint8_t> eventPacket(int64_t id, uint8_t event);    // 2 hurt, 3 death

// "pig" or "minecraft:pig" (any case) -> "minecraft:pig"; empty for a type this server does not support.
std::string resolveType(const std::string& name);
std::string typeList();                 // "pig, cow, ..."

// Returns the new id, or 0 when the type, dimension or position is unusable or maxMobs is reached.
int64_t spawn(const std::string& type, int dimension, float x, float y, float z, float yaw, int maxMobs);
bool remove(int64_t id);
// A mob read from the save or the map: keeps its data and ignores max-mobs (nothing saved may be dropped because the
// limit was lowered). Returns the new id, or 0 for an unusable mob or above the hard limit.
int64_t restore(const Mob& m);
uint64_t revision();                    // changes whenever a mob appears, dies or is removed
void touch();
size_t removeAll();
int64_t newestId();                     // 0 when there are none
const std::map<int64_t, Mob>& all();

struct Viewer {
    int64_t id = 0;                                                   // the player's entity id
    int dimension = 0;
    const std::set<std::pair<int32_t, int32_t>>* chunks = nullptr;    // chunks the player's client holds
};

// Brings the viewers up to date: a mob is shown when it is in the viewer's dimension and in a chunk the viewer holds.
// At most `limit` show/hide operations per call, shared fairly between the viewers; the rest follow on later calls.
// Viewers missing from the list are forgotten. emit(viewerId, mob, id): mob == nullptr means "hide id".
size_t sync(const std::vector<Viewer>& viewers, int limit,
            const std::function<void(int64_t, const Mob*, int64_t)>& emit);
void forgetViewer(int64_t playerEntityId);      // the client dropped its entities (dimension change)

// Where a mob can stand in the column (x, z), starting at height fromY: on fromY if that is inside a low block
// (slab), otherwise on the first solid thing at most 32 blocks below. top(x, y, z) is the collision height of a block
// (0 = passable). False when the spot is inside a full block or there is no floor.
bool findFooting(int32_t x, float fromY, int32_t z, int32_t minY, int32_t maxY,
                 const std::function<float(int32_t, int32_t, int32_t)>& top, float& feetY);

Mob* find(int64_t id);
// Up to `limit` ids of mobs for which active() is true, continuing after the last one handed out (round robin).
std::vector<int64_t> nextBatch(int limit, const std::function<bool(const Mob&)>& active);
bool isShown(int64_t playerEntityId, int64_t mobId);    // has this player been sent the mob?
std::vector<uint8_t> movePacket(const Mob& m);

// Packets (each starts with its packet id, ready for queueGamePacket).
std::vector<uint8_t> addPacket(const Mob& m);
std::vector<uint8_t> removePacket(int64_t id);

// MobsNet.cpp: call once per server loop; does its work at most 20 times a second.
void tickViewers();

}  // namespace mobs
