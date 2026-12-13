#pragma once
#include <string>
#include <cstdint>
#include <algorithm>
#include <cctype>
#include "Config.h"

// ---------------------------------------------------------------------------
// Game modes -- now PER PLAYER (ClientState::gameMode), like vanilla.
//
// `gamemode=` in server.properties is only the DEFAULT for players who have no
// saved data yet (see PlayerData.cpp). /gamemode changes one player's mode and
// the new mode is saved with their player data.
//
// Wire values (Bedrock GameType): 0 survival, 1 creative, 2 adventure,
// 6 spectator.
// ---------------------------------------------------------------------------

namespace gm {
constexpr int32_t Survival  = 0;
constexpr int32_t Creative  = 1;
constexpr int32_t Adventure = 2;
constexpr int32_t Spectator = 6;

// AbilitySet bit flags (UpdateAbilities "allowed" / "enabled").
constexpr uint32_t kBuild            = 1u << 0;
constexpr uint32_t kMine             = 1u << 1;
constexpr uint32_t kDoors            = 1u << 2;
constexpr uint32_t kContainers       = 1u << 3;
constexpr uint32_t kAttackPlayer     = 1u << 4;
constexpr uint32_t kAttackMobs       = 1u << 5;
constexpr uint32_t kOperatorCommands = 1u << 6;
constexpr uint32_t kTeleport         = 1u << 7;
constexpr uint32_t kInvulnerable     = 1u << 8;
constexpr uint32_t kFlying           = 1u << 9;
constexpr uint32_t kMayFly           = 1u << 10;
constexpr uint32_t kInstantBuild     = 1u << 11;
constexpr uint32_t kNoClip           = 1u << 17;

inline bool isValid(int32_t mode) {
    return mode == Survival || mode == Creative || mode == Adventure || mode == Spectator;
}

// Parses survival|s|0, creative|c|1, adventure|a|2, spectator|sp|6 (case-insensitive).
// "default"/"d" is NOT handled here -- callers map it to defaultMode().
inline bool parse(std::string v, int32_t& out) {
    std::transform(v.begin(), v.end(), v.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (v == "survival"  || v == "s" || v == "0") { out = Survival;  return true; }
    if (v == "creative"  || v == "c" || v == "1") { out = Creative;  return true; }
    if (v == "adventure" || v == "a" || v == "2") { out = Adventure; return true; }
    if (v == "spectator" || v == "sp" || v == "6") { out = Spectator; return true; }
    return false;
}

// The configured default mode (server.properties `gamemode=`); survival if unrecognised.
inline int32_t defaultMode() {
    int32_t m = Survival;
    parse(getConfig().gamemode, m);
    return m;
}

inline const char* name(int32_t mode) {
    switch (mode) {
        case Creative:  return "creative";
        case Adventure: return "adventure";
        case Spectator: return "spectator";
        default:        return "survival";
    }
}

inline const char* displayName(int32_t mode) {
    switch (mode) {
        case Creative:  return "Creative";
        case Adventure: return "Adventure";
        case Spectator: return "Spectator";
        default:        return "Survival";
    }
}

inline bool isCreative(int32_t mode) { return mode == Creative; }

// Adventure and spectator players may not break or place blocks.
inline bool canBuild(int32_t mode) { return mode == Survival || mode == Creative; }

// Only creative players may take items out of the creative menu.
inline bool canUseCreativeMenu(int32_t mode) { return mode == Creative; }

// Reach in blocks: creative is longer than survival (a little slack is kept
// on top of vanilla's values because the server only knows the position from
// the last PlayerAuthInput).
inline float reachBlocks(int32_t mode) { return mode == Creative ? 7.0f : 6.0f; }

// "enabled" ability flags for a mode. Operators additionally get the
// operator-commands and teleport abilities (that is what makes the client
// treat them as an operator).
inline uint32_t enabledAbilities(int32_t mode, bool isOperator) {
    uint32_t a;
    switch (mode) {
        case Creative:
            a = kBuild | kMine | kDoors | kContainers | kAttackPlayer | kAttackMobs
              | kInvulnerable | kMayFly | kInstantBuild;                       // 0xD3F
            break;
        case Adventure:
            a = kDoors | kContainers | kAttackPlayer | kAttackMobs;
            break;
        case Spectator:
            a = kInvulnerable | kMayFly | kNoClip;
            break;
        default: // survival
            a = kBuild | kMine | kDoors | kContainers | kAttackPlayer | kAttackMobs;
            break;
    }
    if (isOperator) a |= kOperatorCommands | kTeleport;
    return a;
}

// "allowed" == the AbilitiesSet field: which ability slots this layer DEFINES a
// value for. It is NOT a permission mask -- the on/off values come from
// enabledAbilities(). Bits 13 (FlySpeed), 14 (WalkSpeed) and 19 (VerticalFlySpeed)
// tell the client to use the speed floats in the packet; if they are missing the
// client ignores them, which skews its movement-speed/FOV maths (this was the
// zoomed-in FOV in survival). Vanilla and Dragonfly always send every bit set
// (0xFFFFF) and let the values decide, so do the same for every mode.
inline uint32_t allowedAbilities(int32_t /*mode*/, bool /*isOperator*/) {
    return 0xFFFFFu;
}
} // namespace gm
