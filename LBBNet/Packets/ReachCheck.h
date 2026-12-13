#pragma once
#include <cmath>
#include "GameMode.h"
#include "../../LBNet/Server/Clients.h"

// ADDED: the one piece of anti-cheat/validation this project had none of --
// every block break and placement used to be trusted unconditionally,
// however far away the target position was from the player's last known
// (server-recorded) position. kMaxReachBlocks is vanilla's own creative-mode
// reach distance; survival's is slightly shorter (around 4.5), but this
// project is creative-only (see sendSetPlayerGameType's call site), so one
// constant is enough -- revisit if survival mode is ever added.
// (Reach now depends on the game mode -- see gm::reachBlocks() in GameMode.h:
// 7 blocks in creative, 6 in survival.)

// True if the block CENTER at (bx, by, bz) is within reach of `state`'s
// last validated position (state.posX/posY/posZ, kept current by every
// PlayerAuthInput -- see that file). This is intentionally the simplest
// correct check (straight-line distance to the block's center), not a
// raycast against the player's view direction -- confirming the player is
// AIMED at the block is a separate, much bigger piece of work (would need
// this project to track look direction + do its own ray/AABB intersection
// against the world) that nothing has asked for yet; this catches the
// actual cheat/desync case that matters here, which is distance.
inline bool withinReach(const ClientState& state, int32_t bx, int32_t by, int32_t bz) {
    float dx = (static_cast<float>(bx) + 0.5f) - state.posX;
    float dy = (static_cast<float>(by) + 0.5f) - state.posY;
    float dz = (static_cast<float>(bz) + 0.5f) - state.posZ;
    float distSq = dx * dx + dy * dy + dz * dz;
    const float reach = gm::reachBlocks(state.gameMode);
    return distSq <= (reach * reach);
}
