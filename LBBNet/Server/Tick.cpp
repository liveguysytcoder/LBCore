#include "Tick.h"
#include "FileUtil.h"
#include "../Packets/SetTimePacket.h"
#include "../Packets/GameRulesChangedPacket.h"
#include "../Packets/GamePacketSender.h"
#include "../World/ImportedWorld.h"
#include "../../Config/Config.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace std;

namespace ticking {

namespace {
int64_t g_period = 50000000;       // ns per tick
float g_rate = kDefaultRate;
int64_t g_next = 0;
bool g_started = false;
bool g_frozen = false;
int g_steps = 0;
deque<int64_t> g_done;             // completion times of the last 100 ticks
deque<int64_t> g_work;             // their work, ns
int64_t g_tickStart = 0;
uint64_t g_ticksRun = 0, g_behindResets = 0;
int64_t g_behindNs = 0;
int64_t g_lastSlowWarn = 0;

uint64_t g_gameTick = 0;
int64_t g_dayTime = 0;
bool g_cycle = true;
string g_path;
uint64_t g_savedTick = ~0ULL;
bool g_savedCycle = true;
int g_sinceTimeSent = 0;
constexpr int kTimeSyncTicks = 200;       // every 10 seconds
}

int64_t monotonicNs() { return chrono::duration_cast<chrono::nanoseconds>(chrono::steady_clock::now().time_since_epoch()).count(); }

void reset(int64_t nowNs) {
    g_next = nowNs + g_period;
    g_started = true;
    g_steps = 0;
    g_done.clear(); g_work.clear();
    g_ticksRun = 0; g_behindResets = 0; g_behindNs = 0;
}

int dueTicks(int64_t now) {
    if (!g_started) reset(now);
    if (g_frozen) {
        g_next = now + g_period;                     // no backlog builds up while frozen
        g_behindNs = 0;
        const int n = min(g_steps, 5);
        g_steps -= n;
        return n;
    }
    const int64_t behind = now - g_next;
    g_behindNs = max<int64_t>(0, behind);
    if (behind < 0) return 0;
    if (behind > 2000000000LL) {                      // vanilla gives up after 2 seconds
        cout << "[Tick] Can't keep up! Is the server overloaded? Running " << behind / 1000000 << " ms (" << behind / g_period
             << " ticks) behind\n";
        g_behindResets++;
        g_next = now + g_period;
        g_behindNs = 0;
        return 1;
    }
    int n = int(behind / g_period) + 1;
    if (n > 5) n = 5;                                 // the rest follows on the next call, after the network got a turn
    g_next += int64_t(n) * g_period;
    return n;
}

int msUntilNextTick(int64_t now) {
    if (g_frozen) return g_steps > 0 ? 0 : 50;
    const int64_t d = g_next - now;
    if (d <= 0) return 0;
    return int(min<int64_t>(50, (d + 999999) / 1000000));
}

void tickStarted(int64_t now) { g_tickStart = now; }

void tickFinished(int64_t now) {
    const int64_t work = max<int64_t>(0, now - g_tickStart);
    g_done.push_back(now); g_work.push_back(work);
    if (g_done.size() > 100) { g_done.pop_front(); g_work.pop_front(); }
    g_ticksRun++;
    if (work > 200000000LL && now - g_lastSlowWarn > 5000000000LL) {
        g_lastSlowWarn = now;
        cout << "[Tick] A tick took " << work / 1000000 << " ms (the budget is " << g_period / 1000000 << " ms)\n";
    }
}

bool setRate(float r) {
    if (!(r >= 1.0f && r <= 10000.0f)) return false;
    g_rate = r;
    g_period = int64_t(1e9 / double(r));
    if (g_started) g_next = monotonicNs() + g_period;
    return true;
}
float rate() { return g_rate; }
void setFrozen(bool f) { g_frozen = f; if (!f) { g_steps = 0; if (g_started) g_next = monotonicNs() + g_period; } }
bool frozen() { return g_frozen; }
void requestSteps(int n) { if (g_frozen && n > 0) g_steps += min(n, 100000); }
bool sprinting() { return false; }

Stats stats() {
    Stats s;
    s.ticksRun = g_ticksRun; s.behindResets = g_behindResets; s.behindMs = g_behindNs / 1000000;
    if (g_done.size() >= 2) {
        // Ticks completed in the last 5 seconds of the window, per second -- the target rate when the server keeps up.
        const int64_t last = g_done.back();
        size_t first = g_done.size() - 1;
        while (first > 0 && last - g_done[first - 1] <= 5000000000LL) first--;
        const double span = double(last - g_done[first]) / 1e9;
        if (span > 0 && g_done.size() - 1 - first > 0) s.tps = min<double>(g_rate, double(g_done.size() - 1 - first) / span);
        if (g_frozen) s.tps = 0;
    }
    if (!g_work.empty()) {
        double sum = 0, mx = 0;
        for (int64_t w : g_work) { sum += double(w); mx = max<double>(mx, double(w)); }
        s.msptAvg = sum / double(g_work.size()) / 1e6;
        s.msptMax = mx / 1e6;
    }
    return s;
}

string describe() {
    const Stats s = stats();
    char buf[320];
    snprintf(buf, sizeof buf, "Target %.2f TPS (%.1f ms per tick)%s. Running %.2f TPS, %.2f ms/tick average (max %.2f), %llu ticks run, %lld ms behind schedule",
             double(g_rate), double(g_period) / 1e6, g_frozen ? ", FROZEN" : "", s.tps, s.msptAvg, s.msptMax,
             (unsigned long long)s.ticksRun, (long long)s.behindMs);
    return buf;
}

// ---------------------------------------------------------------------------------------------- time
uint64_t gameTick() { return g_gameTick; }
int32_t dayTime() { return int32_t(g_dayTime); }
int64_t dayNumber() { return int64_t(g_gameTick / kDayLength); }
bool daylightCycle() { return g_cycle; }

void setDaylightCycle(bool on) {
    if (g_cycle == on) return;
    g_cycle = on;
    forEachClient([&](ClientState& c) { if (c.spawned) { sendGameRulesChanged(serverSocket, c.addr, c, "dodaylightcycle", true, on); flushGamePackets(serverSocket, c.addr, c); } });
    broadcastTime();
}

void setDayTime(int64_t t) {
    g_dayTime = ((t % kDayLength) + kDayLength) % kDayLength;
    broadcastTime();
}
void addDayTime(int64_t t) { setDayTime(g_dayTime + t); }

bool advanceTime() {
    g_gameTick++;
    if (g_cycle) g_dayTime = (g_dayTime + 1) % kDayLength;
    if (++g_sinceTimeSent >= kTimeSyncTicks) { g_sinceTimeSent = 0; return true; }
    return false;
}

bool timeByName(const string& n, int32_t& out) {
    if (n == "day") out = 1000;
    else if (n == "noon") out = 6000;
    else if (n == "sunset") out = 12000;
    else if (n == "night") out = 13000;
    else if (n == "midnight") out = 18000;
    else if (n == "sunrise") out = 23000;
    else return false;
    return true;
}

void sendTimeTo(ClientState& s) {
    sendSetTime(serverSocket, s.addr, s, dayTime());
    flushGamePackets(serverSocket, s.addr, s);
}
void broadcastTime() { forEachClient([](ClientState& c) { if (c.spawned) sendTimeTo(c); }); g_sinceTimeSent = 0; }

// ---------------------------------------------------------------------------------------------- saving
void load(const string& worldPath) {
    g_path = worldPath.empty() ? string() : worldPath + "/tick_state.txt";
    g_gameTick = 0; g_dayTime = 0; g_cycle = true;
    bool fromFile = false;
    if (!g_path.empty()) {
        ifstream f(g_path);
        string magic; long long gt = 0, dt = 0; int cyc = 1;
        if (f && (f >> magic >> gt >> dt >> cyc) && magic == "LBTICK1" && gt >= 0) {
            g_gameTick = uint64_t(gt); g_dayTime = ((dt % kDayLength) + kDayLength) % kDayLength; g_cycle = cyc != 0;
            fromFile = true;
        } else if (f) cout << "[Tick] " << g_path << " is unreadable -- starting from the map's own time\n";
    }
    if (!fromFile) {
        int64_t v;
        if (importedLevelInt("currentTick", v) && v >= 0) g_gameTick = uint64_t(v);
        if (importedLevelInt("Time", v) && v >= 0) g_dayTime = v % kDayLength;
        if (importedLevelInt("dodaylightcycle", v)) g_cycle = v != 0;
    }
    const int cfg = getConfig().daylightCycle;               // -1: follow the map, 0 / 1: forced
    if (cfg == 0) g_cycle = false; else if (cfg == 1) g_cycle = true;
    g_savedTick = ~0ULL; g_savedCycle = g_cycle; g_sinceTimeSent = 0;
    cout << "[Tick] Game time " << g_gameTick << ", time of day " << g_dayTime << ", daylight cycle " << (g_cycle ? "on" : "off") << "\n";
}

void save() {
    if (g_path.empty()) return;
    const string tmp = g_path + ".tmp";
    {
        ofstream f(tmp, ios::trunc);
        if (!f) { cout << "[Tick] cannot write " << tmp << "\n"; return; }
        f << "LBTICK1 " << g_gameTick << " " << g_dayTime << " " << (g_cycle ? 1 : 0) << "\n";
    }
    if (!replaceFile(tmp, g_path)) cout << "[Tick] could not replace " << g_path << "\n";
    g_savedTick = g_gameTick;
}

void saveIfChanged() {
    static uint64_t lastCheck = 0;
    if (g_gameTick - lastCheck < 600 && g_gameTick != 0) return;     // at most every 30 seconds of game time
    lastCheck = g_gameTick;
    if (g_gameTick != g_savedTick) save();
}

}  // namespace ticking
