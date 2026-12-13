#pragma once
#include <cstdint>
#include <vector>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Handles an incoming PlayerAction packet (36 / 0x24). CONFIRMED against
// gophertunnel's real packet/player_action.go for the wire format, and
// Dragonfly's real server/session/handler_player_action.go +
// server/player/player.go for the actual behavior:
//
//   - ActionType 0  (StartBreak):            just remember the position --
//     Dragonfly's StartBreaking() does NOT destroy the block here.
//   - ActionType 26 (PredictDestroyBlock) or
//     ActionType 2  (StopBreak):              THIS is what actually destroys
//     the block (Dragonfly's FinishBreaking() -> BreakBlock()).
//   - ActionType 13 (CreativePlayerDestroyBlock): confirmed to do NOTHING in
//     Dragonfly's own handler -- despite the name, it is not what triggers
//     destruction. Kept here only as a documented no-op so it isn't
//     mistaken for unhandled input later.
//
// This project has no persistent per-block world storage (terrain is
// generated on the fly). UPDATED: broken positions used to only be recorded
// per-client (ClientState.brokenBlocks) and never actually applied if a
// chunk got regenerated or resent -- and UpdateBlock only ever went back to
// the breaking client, not anyone else. Both are fixed now: breakBlockAt()
// (PlayerActionPacket.cpp) records the edit globally via WorldEdits.h,
// which LevelChunkPacket.cpp's generator now consults, and broadcasts
// UpdateBlock to every spawned client via UpdateBlockBroadcast.h.
// ClientState.brokenBlocks itself is no longer written to; left in place
// rather than removed in case something else comes to depend on a
// per-client view of this later.
void handlePlayerAction(int sock, sockaddr_in clientAddr, ClientState& state,
                         const vector<uint8_t>& data, size_t offset);

// Shared by PlayerAuthInput's embedded block actions. actionType uses PlayerActionType numbering
// (0 StartDestroy, 1 AbortDestroy, 2 StopDestroy, 13 CreativeDestroy, 26 PredictDestroy).
// `face` (0 down .. 5 east) is the face the player is looking at; only used for the crack particles.
void applyBlockAction(ClientState& state, int32_t actionType, int32_t bx, int32_t by, int32_t bz, int32_t face = 1);
