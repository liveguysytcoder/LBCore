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

// True if any part of the block at (bx, by, bz) is within reach of `state`'s
// last validated position (state.posX/posY/posZ, kept current by every
// PlayerAuthInput). The client measures to the point it clicked on the block,
// so this measures to the NEAREST point of the block: measuring to the centre
// rejected far clicks the client considered valid. No line-of-sight raycast.
inline bool withinReach(const ClientState& state, int32_t bx, int32_t by, int32_t bz) {
    const auto gap = [](float p, int32_t block) {
        const float lo = static_cast<float>(block), hi = lo + 1.0f;
        return p < lo ? lo - p : (p > hi ? p - hi : 0.0f);
    };
    const float dx = gap(state.posX, bx), dy = gap(state.posY, by), dz = gap(state.posZ, bz);
    const float reach = gm::reachBlocks(state.gameMode);
    return dx * dx + dy * dy + dz * dz <= reach * reach;
}
