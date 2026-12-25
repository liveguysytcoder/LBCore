#pragma once
// Doors, trapdoors, fence gates, levers and buttons: what a player's click does, their collision height and the
// buttons that are waiting to release. The open / pressed state is an ordinary block state, saved with the block
// edits; only the pending releases have their own file. No redstone. See docs/DOORS.md.
#include <cstddef>
#include <cstdint>
#include <string>

struct ClientState;

namespace openables {

enum class Kind { None, Door, Trapdoor, Gate, Lever, Button };

Kind kindOf(const std::string& name);
// One of the above that a hand can work: everything except the iron door and the iron trapdoor.
bool handOperable(const std::string& name);

// Is the door at x,y,z open? The lower half decides for both. False when the block is not a door or its state is
// unknown; `open` is then untouched.
bool doorOpenAt(int32_t x, int32_t y, int32_t z, bool& open);
// Network hash of one half of a newly placed, shut door. `look` is the player's facing: 0 south, 1 west, 2 north, 3 east.
int32_t placedDoorHash(const std::string& name, int look, bool hingeRight, bool upper);
// An open trapdoor at x,y,z: nothing can rest on it.
bool isOpenTrapdoor(int32_t x, int32_t y, int32_t z);
// The block at x,y,z changed. If it no longer holds anything, levers and buttons attached to it drop off.
void dropUnsupported(int32_t x, int32_t y, int32_t z);
// The height of the other half of the door at x,y,z. False when there is none (not a door, or a lone half).
bool otherHalf(int32_t x, int32_t y, int32_t z, int32_t& otherY);

// Collision height (BlockCollision.h) of a door half judged on its own state, a trapdoor or a fence gate.
float collisionTop(const std::string& name, int32_t hash);
// The same for the door at x,y,z, following the lower half.
float doorTopAt(int32_t x, int32_t y, int32_t z);

// The PlaySound name for opening (on = true) or closing; pressing or releasing for a button.
std::string soundName(const std::string& name, bool on);

// Works the block at x,y,z in the current dimension: toggle or press, broadcast, sound. The caller has already
// checked who may do it and from where. False, with nothing changed, if the block or its state is not understood.
bool use(const ClientState& player, int32_t x, int32_t y, int32_t z);

void tick();                                   // one game tick: releases buttons, saves changed timers now and then
void load(const std::string& stateDir);        // button_ticks.nbt of every dimension
void save();
size_t pendingReleases();

}  // namespace openables
