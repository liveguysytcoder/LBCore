#pragma once
// How one mob moves in one game tick: gravity, wandering, turning, collision, stepping and jumping up one block, and
// liquids. No networking and no globals: blocks are asked for through MobWorld, so it can be tested on any terrain.
#include "Mobs.h"
#include <functional>
#include <random>

struct ClientState;

namespace mobs {

enum class Liquid { None, Water, Lava };

struct MobWorld {
    // Collision height of a block above its cell floor: 0 passable, 1 full, 1.5 fence/wall.
    std::function<float(int32_t, int32_t, int32_t)> top;
    // Liquid in a cell; `height` is how far up the cell it reaches (0..1).
    std::function<Liquid(int32_t, int32_t, int32_t, float&)> liquid;
    // False for columns a mob must not move into (no player holds them, or the map has nothing there).
    std::function<bool(int32_t, int32_t)> canEnter;
    int32_t minY = -64, maxY = 319;
    // The high side of an upright stair block: 0 +x, 1 -x, 2 +z, 3 -z; -1 for anything else. Optional.
    std::function<int(int32_t, int32_t, int32_t)> stair;
};

// True when a mob of this type with its feet at x,y,z overlaps no block.
bool fits(const MobWorld& w, const std::string& type, float x, float y, float z);

// Advances the mob one tick. wander=false: it never starts walking on its own (panic, gravity and liquids still apply).
// Returns false when it fell out of the world or finished dying and should be removed.
bool step(Mob& m, const MobWorld& w, std::mt19937& rng, bool wander);

// The real blocks of the current dimension (MobsWorld.cpp): imported map plus edits. canEnter only rejects columns
// the map does not have; the caller adds "a player holds it".
// throughDoors: closed doors that can be opened by hand count as passable (for a mob that is following a path).
MobWorld realWorld(bool throughDoors = false);

// The highest surface inside layer `by` (floor height in (by, by+1], or higher for a fence) under a mob of this size
// standing at x,z. False when there is nothing to stand on in that layer.
bool supportIn(const MobWorld& w, const Size& s, float x, float z, int32_t by, float& surface);

// A door or fence gate: its current state, and the block hash of the same block opened. False for other blocks or a
// state layout this server does not know.
struct DoorState { bool open = false, openable = false; int32_t openHash = 0; };
bool doorState(const std::string& name, int32_t hash, DoorState& out);
// weirdo_direction of an upright stair (0 +x, 1 -x, 2 +z, 3 -z), or -1.
int stairDirection(const std::string& name, int32_t hash);

// MobsNet.cpp: a player hit entity `entityId`. False when it is not a mob. The caller checks lobby protection first.
bool playerAttack(ClientState& attacker, uint64_t entityId);

// MobsNet.cpp: one game tick for all mobs, at most mob-physics-per-tick of them.
void tick();

}  // namespace mobs
