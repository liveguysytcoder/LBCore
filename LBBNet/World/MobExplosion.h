#pragma once
// A creeper going off: hurts players and mobs, and breaks blocks only when lobby protection is off and the map's
// mobGriefing rule allows it.
#include "Mobs.h"

namespace mobs {

// Damage to something `distance` blocks from a blast of this power, `exposure` (0..1) of it unshielded.
float explosionDamage(float distance, float power, float exposure, int difficulty);
// Whether explosions may change blocks here and now.
bool explosionsBreakBlocks();
// Explodes at (x, y, z) in `dimension`. `source` is the exploding mob (not hurt by itself; the caller removes it).
// Returns the number of blocks broken.
int explode(int dimension, float x, float y, float z, int64_t source);

}  // namespace mobs
