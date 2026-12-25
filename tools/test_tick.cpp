// The tick system: pacing at 20 per second with a fake clock, catch-up limits, freeze / step / rate, statistics, game time and the
// day, saving, and that dropped items count their life and pickup delay in game ticks. No network, no real waiting.
#include "../Config/Config.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Packets/ItemLookup.h"
#include "../LBBNet/Packets/PlayerInventory.h"
#include "../LBBNet/Server/Tick.h"
#include "../LBBNet/World/ItemEntities.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace std;
namespace fs = std::filesystem;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static int g_setTime = 0;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>& p) { if (!p.empty() && p[0] == 10) g_setTime++; }
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)
constexpr int64_t kMs = 1000000;

// Runs `ms` milliseconds of fake time in steps of `stepMs`; returns the ticks that were due.
static int run(int64_t& now, int ms, int stepMs, int* maxPerCall = nullptr) {
    int total = 0, mx = 0;
    for (int t = 0; t < ms; t += stepMs) {
        now += stepMs * kMs;
        const int n = ticking::dueTicks(now);
        total += n; mx = max(mx, n);
        for (int i = 0; i < n; i++) { ticking::tickStarted(now); ticking::tickFinished(now + 10 * kMs); }
    }
    if (maxPerCall) *maxPerCall = mx;
    return total;
}

int main() {
    getConfig();
    // ---- pacing
    {
        int64_t now = 1000 * kMs;
        ticking::setRate(20); ticking::setFrozen(false); ticking::reset(now);
        int mx = 0;
        const int n = run(now, 10000, 7, &mx);            // 10 seconds, polled every 7 ms
        CHECK(n >= 199 && n <= 201);
        CHECK(mx <= 1);
        // the loop never waits longer than a tick
        CHECK(ticking::msUntilNextTick(now) <= 50);
        CHECK(ticking::msUntilNextTick(now + 1000 * kMs) == 0);
    }
    {   // polled rarely (every 120 ms, like a busy loop): still 20 per second on average, bursts of at most 5
        int64_t now = 0; ticking::reset(now);
        int mx = 0;
        const int n = run(now, 10000, 120, &mx);
        CHECK(n >= 198 && n <= 202 && mx <= 5);
    }
    {   // a 1 second stall: 20 ticks owed, handed out 5 at a time, then nothing
        int64_t now = 0; ticking::reset(now);
        now += 1000 * kMs;
        int total = 0, calls = 0;
        for (int i = 0; i < 10; i++) { const int n = ticking::dueTicks(now); if (n) calls++; total += n; CHECK(n <= 5); }
        CHECK(total >= 19 && total <= 21 && calls >= 4);
        // a stall of more than 2 seconds: the backlog is given up ("can't keep up"), one tick runs, the schedule restarts
        const uint64_t before = ticking::stats().behindResets;
        now += 5000 * kMs;
        CHECK(ticking::dueTicks(now) == 1);
        CHECK(ticking::stats().behindResets == before + 1);
        CHECK(ticking::dueTicks(now) == 0);
        now += 50 * kMs;
        CHECK(ticking::dueTicks(now) == 1);
    }
    // ---- rate
    {
        int64_t now = 0;
        CHECK(!ticking::setRate(0) && !ticking::setRate(-5) && !ticking::setRate(20000) && !ticking::setRate(NAN));
        CHECK(ticking::rate() == 20.0f);
        CHECK(ticking::setRate(40)); ticking::reset(now);
        const int n = run(now, 10000, 5);
        CHECK(n >= 398 && n <= 402);
        CHECK(ticking::setRate(10)); ticking::reset(now);
        const int m = run(now, 10000, 5);
        CHECK(m >= 98 && m <= 102);
        ticking::setRate(20);
    }
    // ---- freeze and step
    {
        int64_t now = 0; ticking::reset(now);
        ticking::setFrozen(true);
        CHECK(run(now, 3000, 10) == 0);                  // frozen: nothing runs and no backlog piles up
        CHECK(ticking::msUntilNextTick(now) == 50);
        ticking::requestSteps(7);
        CHECK(ticking::msUntilNextTick(now) == 0);
        CHECK(ticking::dueTicks(now) == 5 && ticking::dueTicks(now) == 2 && ticking::dueTicks(now) == 0);
        ticking::setFrozen(false);
        ticking::requestSteps(9);                        // steps only exist while frozen
        now += 10 * kMs;
        CHECK(ticking::dueTicks(now) <= 1);
        CHECK(!ticking::sprinting());
    }
    // ---- statistics
    {
        int64_t now = 0; ticking::reset(now);
        run(now, 8000, 10);
        const ticking::Stats s = ticking::stats();
        CHECK(s.tps > 19.0 && s.tps <= 20.0);
        CHECK(s.msptAvg > 9.0 && s.msptAvg < 11.0 && s.msptMax >= s.msptAvg);
        CHECK(ticking::describe().find("Target 20.00 TPS") != string::npos);
    }
    // ---- game time and the day
    {
        const fs::path dir = fs::temp_directory_path() / "lb_tick_test";
        fs::remove_all(dir); fs::create_directories(dir);
        ticking::load(dir.string());
        CHECK(ticking::gameTick() == 0 && ticking::dayTime() == 0 && ticking::daylightCycle());
        g_clients.clear();
        int sync = 0;
        for (int i = 0; i < 24000; i++) if (ticking::advanceTime()) sync++;
        CHECK(sync == 120);                              // a time sync every 200 ticks
        CHECK(ticking::gameTick() == 24000 && ticking::dayTime() == 0 && ticking::dayNumber() == 1);
        for (int i = 0; i < 6000; i++) ticking::advanceTime();
        CHECK(ticking::dayTime() == 6000);
        ticking::setDaylightCycle(false);
        for (int i = 0; i < 500; i++) ticking::advanceTime();
        CHECK(ticking::dayTime() == 6000 && ticking::gameTick() == 30500);   // the day stands still, game time does not
        ticking::setDayTime(-1); CHECK(ticking::dayTime() == 23999);
        ticking::setDayTime(24000 * 5 + 13000); CHECK(ticking::dayTime() == 13000);
        ticking::addDayTime(11500); CHECK(ticking::dayTime() == 500);
        int32_t t = 0;
        CHECK(ticking::timeByName("noon", t) && t == 6000 && ticking::timeByName("midnight", t) && t == 18000 && !ticking::timeByName("teatime", t));
        // saving and loading
        ticking::save();
        ticking::setDaylightCycle(true);
        ticking::load(dir.string());
        CHECK(ticking::gameTick() == 30500 && ticking::dayTime() == 500 && !ticking::daylightCycle());
        // an unreadable file never breaks the start
        { ofstream f(dir / "tick_state.txt", ios::trunc); f << "garbage that is not a state"; }
        ticking::load(dir.string());
        CHECK(ticking::gameTick() == 0 && ticking::dayTime() == 0);
        { ofstream f(dir / "tick_state.txt", ios::trunc); f << "LBTICK1 -5 99999999 1\n"; }
        ticking::load(dir.string());
        CHECK(ticking::gameTick() == 0);
        // the clients are told the time
        ClientState c; c.spawned = true; g_clients = {&c};
        const int before = g_setTime;
        ticking::broadcastTime();
        CHECK(g_setTime == before + 1);
        g_clients.clear();
        fs::remove_all(dir);
    }
    // ---- dropped items live and wait in game ticks
    {
        ClientState p; p.spawned = true; p.receivedAuthInput = true; p.displayName = "T"; p.entityId = 3; p.gameMode = gm::Survival;
        p.posX = 5000.5f; p.posY = 100.0f + 1.62f; p.posZ = 5000.5f;
        g_clients = {&p};
        recordBlockEdit(5000, 99, 5000, "minecraft:stone");
        ClientState::ItemStackSlot s;
        s.name = "minecraft:stick"; s.count = 3; s.stackNetworkId = 1;
        ResolvedItem ri; if (resolveItemName(s.name, 0, ri)) { s.aux = ri.aux; s.blockRuntimeId = ri.blockRuntimeId; }
        spawnDroppedItem(s, 5000.5f, 100.0f, 5000.5f, 0, 0, 0, 1500);          // 1.5 s = 30 ticks before it can be picked up
        int stick = 0;
        auto count = [&]() { int n = 0; for (const auto& m : p.mainInventory) if (m.name == "minecraft:stick") n += m.count; return n; };
        for (int i = 0; i < 28; i++) tickItemEntities();
        CHECK(count() == 0);                                                   // not yet: the delay counts ticks, not time
        for (int i = 0; i < 6; i++) tickItemEntities();
        stick = count();
        CHECK(stick == 3);
        // despawn after exactly 6000 ticks
        p.posX = 9000;                                                         // out of reach
        spawnDroppedItem(s, 5000.5f, 100.0f, 5000.5f, 0, 0, 0, 0);
        const uint64_t rev = droppedItemsRevision();
        for (int i = 0; i < 5990; i++) tickItemEntities();
        CHECK(droppedItemsRevision() == rev);
        for (int i = 0; i < 20; i++) tickItemEntities();
        CHECK(droppedItemsRevision() != rev);
        g_clients.clear();
    }
    if (failures == 0) printf("tick tests passed\n");
    return failures != 0;
}
