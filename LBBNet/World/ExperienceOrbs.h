#pragma once
#include <cstdint>
#include "NbtTree.h"

// Experience orbs: small entities that fall, drift towards the nearest player and are added to their XP when touched.
// They live on the server (they stay when the player who caused them leaves), disappear after 5 minutes and are saved
// with the other entities (EntitySave.cpp).
namespace orbs {

// Drops `points` of XP as orbs around (x, y, z), split into vanilla's orb sizes (1, 3, 7, 17, 37, 73, 149, 307, 617, 1237, 2477).
void spawn(int dimension, float x, float y, float z, int points);
void tick();                       // called from the main loop; runs at 20 ticks per second
bool moving();                     // an orb is on its way somewhere (the loop then polls faster)
size_t count();

Tag save();
void load(const Tag& list);
uint64_t revision();
void forgetViewer(int64_t playerEntityId);   // the client dropped its entities (dimension change)

}  // namespace orbs
