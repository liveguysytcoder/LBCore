#pragma once
// ---------------------------------------------------------------------------
// Weather: rain and thunder, in the Overworld only. One state for the whole world, advanced by the game tick, saved in
// <world>/weather_state.txt and shown to each client with LevelEvent. Lightning is cosmetic. Docs: docs/WEATHER.md.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>

struct ClientState;

namespace weather {

enum class Kind { Clear, Rain, Thunder };

bool raining();
bool thundering();             // true only while it also rains
Kind kind();
const char* name(Kind k);

// duration in ticks; 0 picks a random one (6000..18000, as Bedrock's /weather does).
void set(Kind k, int64_t duration = 0);

bool cycle();                  // doweathercycle: does the weather change by itself
void setCycle(bool on);

void tick();                   // one game tick: the timers, the clients, lightning
void sync();                   // sends the weather to every player whose screen is out of date

// /weather <clear|rain|thunder> [ticks] | query     and     /gamerule <dodaylightcycle|doweathercycle> [true|false]
// `args` includes the command name. Who may run them is Commands.cpp's business.
struct Reply { bool ok; std::string text; };
std::vector<Reply> weatherCommand(const std::vector<std::string>& args);
std::vector<Reply> gameruleCommand(const std::vector<std::string>& args);

// weather_state.txt first, otherwise the map's level.dat, otherwise clear.
void load(const std::string& worldPath);
void save();

// ---- for tests ----
int64_t rainTime();            // ticks until the rain starts or stops
int64_t thunderTime();
void seed(uint32_t s);
// Strikes near a random Overworld player now. False: there was nowhere suitable.
bool strikeNearSomeone();
void strikeAt(int32_t x, int32_t y, int32_t z);   // one bolt (Channeling)

}  // namespace weather
