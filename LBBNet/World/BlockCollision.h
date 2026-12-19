#pragma once
// Collision shapes of the blocks that are really in the world (the imported map plus every edit made on top of it),
// used by dropped items. Falling blocks and placement keep their own rules (Gravity.h, BlockPlacement.h).
//
// The shape is deliberately coarse: only the HEIGHT of the highest collision surface above the cell floor.
//   0      entities pass through (air, liquids, replaceable plants, flowers, torches, signs, rails, plates, ...)
//   1      a full cube; this is also the answer for every block this table does not know, so an unknown or modded
//          block behaves like a solid block instead of letting items fall out of the world
//   <1     bottom slab 0.5, carpet 0.0625, snow layers 0.125 per layer
//   >1     fences and walls, 1.5: their collision reaches into the cell above them
#include <cstdint>
#include <string>

float blockCollisionTop(const std::string& blockName, int32_t blockHash);

// Collision top of the block at (x, y, z) as the server sees it now.
float collisionTopAt(int32_t x, int32_t y, int32_t z);

// True if the point is inside the collision shape of a block (also when it is inside the part of a fence or wall that
// reaches into the next cell up).
bool pointInCollision(float x, float y, float z);

// For a point that pointInCollision() reports as inside: the height of the surface that is directly above it,
// i.e. where something stuck at that point has to be lifted to.
float surfaceAbovePoint(float x, float y, float z);

// The highest collision surface inside the cell (x, y, z), counting the part of a fence or wall that reaches up into it
// from the cell below. False when the cell holds nothing solid. Used to sweep a falling thing cell by cell, so even a
// carpet cannot be skipped over at full speed.
bool collisionSurfaceInCell(int32_t x, int32_t y, int32_t z, float& surface);
