#include "Weather.h"
#include "FileUtil.h"
#include "Tick.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/LevelChunkPacket.h"
#include "../Packets/LevelEventPacket.h"
#include "../World/Dimension.h"
#include "../World/ImportedWorld.h"
#include "../World/WorldEdits.h"
#include "../../Config/Config.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <vector>

using namespace std;

namespace weather {
namespace {

// Vanilla's ranges, in ticks.
constexpr int kRainMin = 12000, kRainMax = 24000, kDryMin = 12000, kDryMax = 180000;
constexpr int kThunderMin = 3600, kThunderMax = 15600, kCalmMin = 12000, kCalmMax = 180000;
constexpr int kStrikeChance = 400;               // per tick of a thunderstorm: one in this many (about every 20 s)
constexpr int kBoltTicks = 10;
constexpr int64_t kBoltIdBase = 6000000;         // mobs use 5000000+
constexpr float kBoltSeenWithin = 160.0f;

bool g_rain = false, g_thunder = false, g_cycle = true;
int64_t g_rainTime = kDryMax, g_thunderTime = kCalmMax;
string g_path;
int g_sinceSave = 0;
mt19937 g_rng{random_device{}()};

struct Bolt { int64_t id; int ticks; };
vector<Bolt> g_bolts;
int64_t g_nextBolt = kBoltIdBase;

int between(int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(g_rng); }
int64_t rainDelay() { return g_rain ? between(kRainMin, kRainMax) : between(kDryMin, kDryMax); }
int64_t thunderDelay() { return g_thunder ? between(kThunderMin, kThunderMax) : between(kCalmMin, kCalmMax); }

void sendWeather(ClientState& c, int bits) {
    const bool rain = bits & 1, thunder = bits & 2;
    const int32_t full = 65535;                  // the event data is the strength
    sendLevelEvent(serverSocket, c.addr, c, rain ? LevelEventType::StartRain : LevelEventType::StopRain, 0, 0, 0, rain ? full : 0);
    sendLevelEvent(serverSocket, c.addr, c, thunder ? LevelEventType::StartThunder : LevelEventType::StopThunder, 0, 0, 0, thunder ? full : 0);
    flushGamePackets(serverSocket, c.addr, c);
}

// Biomes where it never rains (deserts, savannas, badlands) or only snows: no lightning there.
bool noLightningBiome(int id) {
    static const int kIds[] = {2, 10, 11, 12, 13, 17, 26, 30, 31, 35, 36, 37, 38, 39, 130, 140, 158, 163, 164, 165, 166, 167};
    return find(begin(kIds), end(kIds), id) != end(kIds);
}

// The first free cell above the highest block of the column. False: nothing there.
bool groundAt(int32_t x, int32_t z, int32_t& y) {
    const int32_t cx = x >> 4, cz = z >> 4;
    int top = dimensionMaxY();
    if (!chunkHasEdits(cx, cz))
        top = importedWorldActive() ? min(top, importedTopSubChunk(cx, cz) * 16 + 15) : kTerrainSubChunkIndex * 16 + 15;
    for (int h = top; h >= dimensionMinY(); h--)
        if (trueBlockAt(x, h, z) != "minecraft:air") { y = h + 1; return true; }
    return false;
}

void toNearby(float x, float z, const vector<uint8_t>& p) {
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.dimension != kOverworld || fabsf(c.posX - x) > kBoltSeenWithin || fabsf(c.posZ - z) > kBoltSeenWithin) return;
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void removeBolt(int64_t id) {
    vector<uint8_t> p;
    writeVarInt(p, 14);                          // RemoveActor
    writeZigZag64(p, id);
    forEachClient([&](ClientState& c) {          // everyone: removing an unknown actor does nothing
        if (!c.spawned) return;
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void strike(int32_t x, int32_t y, int32_t z) {
    const int64_t id = g_nextBolt++;
    const float fx = x + 0.5f, fy = float(y), fz = z + 0.5f;
    vector<uint8_t> p;
    writeVarInt(p, 13);                          // AddActor, the layout of ExperienceOrbs.cpp without actor data
    writeZigZag64(p, id);
    writeVarInt64(p, uint64_t(id));
    writeString(p, "minecraft:lightning_bolt");
    writeFloat(p, fx); writeFloat(p, fy); writeFloat(p, fz);
    for (int i = 0; i < 7; i++) writeFloat(p, 0.0f);   // velocity, rotation
    writeVarInt(p, 0);                           // attributes
    writeVarInt(p, 0);                           // actor data
    writeVarInt(p, 0); writeVarInt(p, 0);        // synched properties
    writeVarInt(p, 0);                           // links
    writeBool(p, false);
    toNearby(fx, fz, p);
    DimensionScope scope(kOverworld);            // the sounds go to the Overworld's players
    playSoundAt("ambient.weather.thunder", fx, fy, fz, 16.0f, 1.0f);
    playSoundAt("ambient.weather.lightning.impact", fx, fy, fz, 2.0f, 1.0f);
    g_bolts.push_back({id, kBoltTicks});
}

}  // namespace

bool raining() { return g_rain; }
bool thundering() { return g_rain && g_thunder; }
Kind kind() { return !g_rain ? Kind::Clear : g_thunder ? Kind::Thunder : Kind::Rain; }
const char* name(Kind k) { return k == Kind::Clear ? "clear" : k == Kind::Rain ? "rain" : "thunder"; }
bool cycle() { return g_cycle; }
int64_t rainTime() { return g_rainTime; }
int64_t thunderTime() { return g_thunderTime; }
void seed(uint32_t s) { g_rng.seed(s); }

void set(Kind k, int64_t duration) {
    if (duration <= 0) duration = between(6000, 18000);
    g_rain = k != Kind::Clear;
    g_thunder = k == Kind::Thunder;
    g_rainTime = g_thunderTime = duration;
    cout << "[Weather] now " << name(kind()) << " for " << duration << " ticks\n";
    save();
    sync();
}

void setCycle(bool on) {
    if (g_cycle == on) return;
    g_cycle = on;
    save();
}

void sync() {
    const int overworld = (g_rain ? 1 : 0) | (thundering() ? 2 : 0);
    forEachClient([&](ClientState& c) {
        // While a client is loading, anything sent may be lost: send again when it has arrived.
        if (!c.spawned || !c.receivedAuthInput) return;
        if (c.dimensionPending) { c.weatherShown = -1; return; }
        const int want = c.dimension == kOverworld ? overworld : 0;
        if (c.weatherShown == want && c.weatherDimension == c.dimension) return;
        c.weatherShown = want;
        c.weatherDimension = c.dimension;
        sendWeather(c, want);
    });
}

void strikeAt(int32_t x, int32_t y, int32_t z) { strike(x, y, z); }

bool strikeNearSomeone() {
    vector<ClientState*> players;
    forEachClient([&](ClientState& c) { if (c.spawned && c.dimension == kOverworld) players.push_back(&c); });
    if (players.empty()) return false;
    const ClientState& c = *players[size_t(between(0, int(players.size()) - 1))];
    DimensionScope scope(kOverworld);
    const int32_t x = int32_t(floorf(c.posX)) + between(-64, 64), z = int32_t(floorf(c.posZ)) + between(-64, 64);
    if (!c.sentChunks.count({x >> 4, z >> 4})) return false;      // only where the player has terrain
    int32_t y;
    if (!groundAt(x, z, y)) return false;
    if (importedWorldActive() && noLightningBiome(importedBiomeAt(x, min(y, 319), z))) return false;
    strike(x, y, z);
    return true;
}

void tick() {
    if (g_cycle) {
        bool changed = false;
        if (--g_rainTime <= 0) { g_rain = !g_rain; g_rainTime = rainDelay(); changed = true; }
        if (--g_thunderTime <= 0) { g_thunder = !g_thunder; g_thunderTime = thunderDelay(); changed = true; }
        if (changed) {
            cout << "[Weather] now " << name(kind()) << "\n";
            save();
        }
    }
    sync();
    for (size_t i = 0; i < g_bolts.size();) {
        if (--g_bolts[i].ticks > 0) { i++; continue; }
        removeBolt(g_bolts[i].id);
        g_bolts.erase(g_bolts.begin() + long(i));
    }
    if (thundering() && between(1, kStrikeChance) == 1) strikeNearSomeone();
    if (++g_sinceSave >= 600) save();            // the timers, every 30 seconds
}

namespace {
string lowered(string s) {
    for (char& c : s) c = char(tolower((unsigned char)c));
    return s;
}
}  // namespace

vector<Reply> weatherCommand(const vector<string>& a) {
    const vector<Reply> usage{{false, "Usage: /weather <clear|rain|thunder> [duration in ticks, 0 - 1000000] | query"}};
    const string sub = a.size() > 1 ? lowered(a[1]) : string();
    if (sub == "query" && a.size() == 2) return {{true, string("Weather state is: ") + name(kind())}};
    Kind k;
    if (sub == "clear") k = Kind::Clear;
    else if (sub == "rain") k = Kind::Rain;
    else if (sub == "thunder") k = Kind::Thunder;
    else return usage;
    long long duration = 0;
    if (a.size() > 2) {
        char* end = nullptr;
        duration = strtoll(a[2].c_str(), &end, 10);
        if (a.size() > 3 || a[2].empty() || *end != 0 || duration < 0 || duration > 1000000) return usage;
    }
    set(k, duration);
    return {{true, k == Kind::Clear ? "Changing to clear weather" : k == Kind::Rain ? "Changing to rainy weather" : "Changing to rain and thunder"}};
}

vector<Reply> gameruleCommand(const vector<string>& a) {
    const vector<Reply> usage{{false, "Usage: /gamerule <dodaylightcycle|doweathercycle> [true|false]"}};
    if (a.size() < 2 || a.size() > 3) return usage;
    const string rule = lowered(a[1]);
    const bool day = rule == "dodaylightcycle";
    if (!day && rule != "doweathercycle") return usage;
    if (a.size() == 2) return {{true, rule + " = " + ((day ? ticking::daylightCycle() : cycle()) ? "true" : "false")}};
    const string v = lowered(a[2]);
    if (v != "true" && v != "false") return usage;
    const bool on = v == "true";
    if (day) { ticking::setDaylightCycle(on); ticking::save(); }
    else setCycle(on);
    vector<Reply> out{{true, "Game rule " + rule + " has been updated to " + v}};
    const int forced = day ? getConfig().daylightCycle : getConfig().weatherCycle;
    if (forced >= 0 && (forced != 0) != on)
        out.push_back({true, string("server.properties (") + (day ? "daylight-cycle" : "weather-cycle") + ") will override this at the next start"});
    return out;
}

void load(const string& worldPath) {
    g_path = worldPath.empty() ? string() : worldPath + "/weather_state.txt";
    g_rain = g_thunder = false;
    g_cycle = true;
    g_rainTime = g_thunderTime = 0;
    g_sinceSave = 0;
    g_bolts.clear();
    bool fromFile = false;
    if (!g_path.empty()) {
        ifstream f(g_path);
        string magic;
        int rain = 0, thunder = 0, cyc = 1;
        long long rt = 0, tt = 0;
        if (f && (f >> magic >> rain >> thunder >> rt >> tt >> cyc) && magic == "LBWEATHER1") {
            g_rain = rain != 0; g_thunder = thunder != 0; g_cycle = cyc != 0;
            g_rainTime = rt; g_thunderTime = tt;
            fromFile = true;
        } else if (f) cout << "[Weather] " << g_path << " is unreadable -- starting from the map's own weather\n";
    }
    if (!fromFile) {
        int64_t v;
        if (importedLevelInt("isRaining", v)) g_rain = v != 0;
        if (importedLevelInt("isThundering", v)) g_thunder = v != 0;
        if (importedLevelInt("rainTime", v)) g_rainTime = v;
        if (importedLevelInt("lightningTime", v)) g_thunderTime = v;
        if (importedLevelInt("doweathercycle", v)) g_cycle = v != 0;
    }
    if (g_rainTime <= 0 || g_rainTime > 1000000) g_rainTime = rainDelay();
    if (g_thunderTime <= 0 || g_thunderTime > 1000000) g_thunderTime = thunderDelay();
    const int cfg = getConfig().weatherCycle;    // -1: follow the map, 0 / 1: forced
    if (cfg == 0) g_cycle = false; else if (cfg == 1) g_cycle = true;
    cout << "[Weather] " << name(kind()) << ", weather cycle " << (g_cycle ? "on" : "off") << "\n";
}

void save() {
    g_sinceSave = 0;
    if (g_path.empty()) return;
    const string tmp = g_path + ".tmp";
    {
        ofstream f(tmp, ios::trunc);
        f << "LBWEATHER1 " << (g_rain ? 1 : 0) << " " << (g_thunder ? 1 : 0) << " " << g_rainTime << " " << g_thunderTime << " "
          << (g_cycle ? 1 : 0) << "\n";
        f.flush();
        if (!f) { cout << "[Weather] cannot write " << tmp << "\n"; return; }
    }
    if (!replaceFile(tmp, g_path)) cout << "[Weather] could not replace " << g_path << "\n";
}

}  // namespace weather
