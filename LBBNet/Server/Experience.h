#pragma once
// ---------------------------------------------------------------------------
// Experience: points, levels, the level bar, where XP comes from and what it costs to lose it.
//
//   * A player's XP is two whole numbers, `xpLevel` and `xpPoints` (points collected towards the next level). The bar the
//     client draws is xpPoints / pointsForLevel(xpLevel). Both are saved with the player (PlayerData).
//   * XP comes as orbs (World/ExperienceOrbs.h) from ores, spawners and furnaces; the orbs fly to the player and are added
//     with add(). Nothing else adds XP -- the client never says how much it has.
//   * Dying drops min(level x 7, 100) points as orbs and resets the level, unless keep-inventory is on (then nothing is lost).
//   * The levels are spent by the anvil and the enchanting table through spendLevels().
//   * Docs: docs/EXPERIENCE.md.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include "../../LBNet/Server/Clients.h"

namespace experience {

constexpr int kMaxLevel = 24791;            // the level where the points of one level no longer fit in an int
constexpr int kMaxOrbPoints = 2477;

// Points needed to go from `level` to `level + 1`.
int pointsForLevel(int level);
// Points collected from level 0 up to the start of `level`.
int totalAtLevel(int level);
int total(int level, int points);
void setFromTotal(int total, int& level, int& points);

float progress(const ClientState& s);       // 0 .. just under 1
// Adds points (or removes them with a negative number); carries over levels. Sends the bar to the player.
void add(ClientState& s, int points);
// Spends levels (anvil, enchanting): false and nothing changed if the player has fewer. Points inside the level stay.
bool spendLevels(ClientState& s, int levels);
void setLevels(ClientState& s, int level);  // /xp -5L etc.: whole levels, points kept
// Makes the loaded values safe (a damaged file never gives a negative or absurd level).
void sanitize(ClientState& s);
// Sends level and progress to the player when they changed (force: always, e.g. after a respawn or a dimension change).
void sync(ClientState& s, bool force);

// ---- where XP comes from ----
// Points for breaking this block (ores, spawners, sculk): a random amount in vanilla's range, 0 for other blocks.
int blockBreakPoints(const std::string& blockName);
void onBlockBroken(const std::string& blockName, int dimension, int32_t x, int32_t y, int32_t z);
// Points for taking smelted items out of a furnace: the whole part plus the fraction as a chance, as vanilla does.
int roundedPoints(float xp);
// Death: drops the orbs (not with keepInventory) and resets the player to level 0.
void onDeath(ClientState& s, bool keep);

}  // namespace experience
