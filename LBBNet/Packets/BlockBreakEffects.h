#pragma once
#include <cstdint>
#include <string>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Block-breaking visuals. Per Mojang's "Server-authoritative block breaking" doc, the client predicts the swing
// and the block disappearing, but it does NOT predict any of these -- the server must broadcast them as
// LevelEvent packets to every player, including the one that is mining:
//   * StartBlockCracking / UpdateBlockCracking / StopBlockCracking -> the crack overlay on the block face
//   * ParticlesCrackBlock (one event id per face)                  -> chips flying off while mining
//   * ParticlesDestroyBlock                                        -> the burst + break sound when it breaks
//
// Survival only for the "while mining" events (creative breaks instantly, client-authoritative); the destroy burst
// is sent for both.

// Survival: mining just started on (x, y, z). Starts the crack overlay at a rate matching the estimated break time.
void blockBreakStartEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z);
// Survival: still mining (PlayerBlockAction ContinueDestroyBlock). `face` = 0 down .. 5 east.
void blockBreakContinueEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z, int32_t face);
// Mining was aborted or finished: remove the crack overlay.
void blockBreakStopEffects(int32_t x, int32_t y, int32_t z);
// The block was destroyed: burst of particles + break sound. `blockHash` is the block's network id BEFORE the edit.
void blockBreakDestroyEffects(int32_t x, int32_t y, int32_t z, int32_t blockHash);

// Vanilla break time in ticks for `blockName` with `heldItem` in hand (Server/ToolRules.h). Used only to pace the
// crack animation; the real break is still decided by the client's own prediction.
int32_t estimateBreakTicks(const string& blockName, const string& heldItem, int efficiency = 0);
