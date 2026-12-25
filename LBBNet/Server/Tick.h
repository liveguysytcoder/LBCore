#pragma once
// ---------------------------------------------------------------------------
// The tick system: one clock for the whole server, 20 game ticks per second like vanilla.
//
//   * Every game rule that depends on time (liquids flowing, blocks falling, items and XP orbs moving, furnaces burning,
//     hunger, drowning, fire, the day) advances in whole game ticks, ONE step per tick, driven from here. Nothing keeps
//     its own wall clock any more, so a slow phone makes the game run slower, never skip or double up.
//   * The loop asks dueTicks(now): how many ticks are owed. After a stall it catches up (at most 5 per call so packets
//     keep being answered); more than 2 seconds behind it gives up the backlog, like vanilla's "Can't keep up!".
//   * /tick query | rate <n> | freeze | unfreeze | step [n] (like Java 1.20.3), TPS and MSPT statistics.
//   * Game time and the time of day (24000 ticks) are kept here, saved with the world and sent to the players (SetTime);
//     the day stops when the daylight-cycle rule is off (server.properties `daylight-cycle`, or the map's gamerule).
//   * Docs: docs/TICKS.md.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>

struct ClientState;

namespace ticking {

constexpr int kDayLength = 24000;
constexpr float kDefaultRate = 20.0f;

// ---- the scheduler (all times are monotonic nanoseconds; tests pass their own) ----
int64_t monotonicNs();
void reset(int64_t nowNs);                     // starts the clock; the first tick is due one period later
// How many ticks to run right now (0..5).
int dueTicks(int64_t nowNs);
// Milliseconds the loop may wait for network packets before the next tick is due (0..50; 50 while frozen).
int msUntilNextTick(int64_t nowNs);
// Wrap one tick's work with these to measure MSPT.
void tickStarted(int64_t nowNs);
void tickFinished(int64_t nowNs);

// ---- control (/tick) ----
bool setRate(float ticksPerSecond);            // 1 .. 10000; false when out of range
float rate();
void setFrozen(bool frozen);
bool frozen();
void requestSteps(int n);                      // runs n ticks while frozen
bool sprinting();                              // (not implemented: vanilla's /tick sprint) always false

// ---- statistics ----
struct Stats {
    double tps = 0;            // ticks per second over the last 5 seconds (never above the target rate)
    double msptAvg = 0;        // average work per tick over the last 100 ticks
    double msptMax = 0;
    uint64_t ticksRun = 0;
    uint64_t behindResets = 0; // times the server gave up a backlog ("can't keep up")
    int64_t behindMs = 0;      // how far behind the schedule it is right now
};
Stats stats();
std::string describe();        // one human line: "Target 20 TPS, running 19.97 TPS, 3.2 ms/tick (max 11.0) ..."

// ---- game time and the day ----
uint64_t gameTick();           // ticks since the world was created
int32_t dayTime();             // 0 .. 23999 (0 sunrise, 6000 noon, 12000 sunset, 18000 midnight)
int64_t dayNumber();           // whole days passed
bool daylightCycle();
void setDaylightCycle(bool on);
void setDayTime(int64_t t);    // any number; wrapped into the day
void addDayTime(int64_t t);
// Advances game time by one tick (and the day, if it runs). Returns true when the players should be told the time again.
bool advanceTime();
// Time-of-day names for /time set: day 1000, noon 6000, sunset 12000, night 13000, midnight 18000, sunrise 23000.
bool timeByName(const std::string& name, int32_t& out);

// ---- saving ----
// Reads game time, day time and the daylight rule: tick_state.txt in the world folder first, otherwise the map's level.dat
// (Time, currentTick, dodaylightcycle), otherwise a new world at the start of the day.
void load(const std::string& worldPath);
void save();
void saveIfChanged();

// Tells every spawned player the time of day (SetTime) -- also called when a player joins.
void broadcastTime();
void sendTimeTo(ClientState& s);

}  // namespace ticking
