#include "../../LBBNet/World/Openables.h"
#include "../../LBBNet/Server/Effects.h"
#include "../../LBBNet/World/MobSave.h"
#include "../../LBBNet/Server/Tick.h"
#include "../../LBBNet/World/ExperienceOrbs.h"
#include "../../LBBNet/World/Projectiles.h"
#include "../../LBBNet/Server/RangedUse.h"
#include "../../LBBNet/Server/Furnace.h"
#include "../../LBBNet/Server/Brewing.h"
#include "../../LBBNet/Server/Weather.h"
#include "../../LBBNet/Server/MapNet.h"
#include "../../LBBNet/Server/Crafting.h"
#include "../../LBBNet/Server/AccessNet.h"
#include "../../LBBNet/Server/Console.h"
#include "../../LBBNet/Server/Survival.h"
#include "../../LBBNet/World/EntitySave.h"
#include <iostream>
#include <vector>
#include "Server.h"
#include "Clients.h"
#include "../NetherNet/NetherNetServer.h"
#include "../../LBBNet/Packets/DisconnectPacket.h"
#include "../../LBBNet/Server/PacketHandler.h"
#include "../../Config/Config.h"
#include "../../LBBNet/Server/Commands.h"
#include "../../LBBNet/Server/PlayerData.h"
#include "../../LBBNet/World/Gravity.h"
#include "../../LBBNet/World/Liquids.h"
#include "../../LBBNet/World/ItemEntities.h"
#include "../../LBBNet/World/MapEntities.h"
#include "../../LBBNet/World/Mobs.h"
#include "../../LBBNet/World/MobPhysics.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <deque>
#include <mutex>
#include <thread>

using namespace std;

bool running = true;
int serverSocket = -1;

namespace {

// ---- console: lines typed into the terminal become commands ----
// stdin is read on its own thread (getline blocks), but the lines are only QUEUED here;
// they are executed on the main loop thread like every other piece of game logic.
void consoleReader() {
    string line;
    bool truncated = false;
    while (console::readLimitedLine(cin, line, truncated)) {
        if (truncated) { cout << "[Console] line longer than " << console::kMaxLine << " characters ignored\n"; continue; }
        if (console::sanitize(line)) console::push(line);
    }
    // stdin closed (e.g. started with nohup): the server just keeps running without a console.
}

// Runs the queued lines on the game loop thread, a few per round; a failing command never stops the server.
void drainConsole() {
    string line;
    for (size_t n = 0; n < console::kMaxPerTick && console::pop(line); n++) {
        cout << "[Console] > " << line << "\n";
        try {
            runConsoleCommand(line);
        } catch (const std::exception& e) {
            cout << "[Console] the command failed: " << e.what() << "\n";
        } catch (...) {
            cout << "[Console] the command failed\n";
        }
    }
}

// Ctrl+C / kill: only set a flag; the main loop then saves everyone and shuts down cleanly.
volatile sig_atomic_t g_stopSignal = 0;
void onStopSignal(int) { g_stopSignal = 1; }

// Windows console handler (Platform.h): same flag, plus a way to wait until the shutdown below
// has finished, because closing the console window kills the process when the handler returns.
atomic<bool> g_shutdownDone{false};
#ifdef _WIN32
void requestStop() { g_stopSignal = 1; }
bool shutdownFinished() { return g_shutdownDone.load(); }
#endif

}  // namespace

// One game tick, in vanilla's order: time -> scheduled block updates (liquids, falling blocks) -> entities -> block entities
// -> players. Each system moves exactly one step; none has a clock of its own (Tick.h).
static void runOneGameTick() {
    if (ticking::advanceTime()) ticking::broadcastTime();     // game time, the day, and a time sync every 10 seconds
    weather::tick();                 // rain, thunder, lightning
    liquid::tick();                  // water and lava flow
    openables::tick();               // pressed buttons release themselves
    tickFallingBlocks();             // gravity blocks in the air
    tickItemEntities();              // dropped items: physics, pickup, 5 minute despawn
    orbs::tick();                    // experience orbs: fall, drift to the player, collected
    projectiles::tick();
    effects::tickWorld();            // lingering clouds, effects on mobs             // arrows, tridents and thrown items
    mobs::tick();                    // server mobs: walking, falling, swimming
    furnace::tick();                 // furnaces, blast furnaces and smokers
    brewing::tick();                 // brewing stands
    maps::tick();                    // map rendering (a few rows) and held maps
    survival::tick();                // health, hunger, drowning, fire
    ticking::saveIfChanged();
}

// Runs the ticks that are due (0..5 per call; see ticking::dueTicks) and measures how long each took.
static void runDueGameTicks() {
    const int due = ticking::dueTicks(ticking::monotonicNs());
    for (int i = 0; i < due; i++) {
        ticking::tickStarted(ticking::monotonicNs());
        try { runOneGameTick(); }
        catch (const std::exception& e) { cout << "[ERROR] A game tick failed (" << e.what() << ") -- carrying on\n"; }
        ticking::tickFinished(ticking::monotonicNs());
    }
}

void start() {
    const ServerConfig& config = getConfig();

    cout << "[INFO] Starting NetherNet transport (Minecraft 26.60+, no RakNet)...\n";
    if (!nethernet::startNetherNet()) {
        cout << "[ERROR] Could not start the NetherNet transport - see messages above.\n";
        platformPauseIfOwnConsole();   // Windows double-click: keep the window open (no-op elsewhere)
        return;
    }
    serverSocket = 0;  // "transport is up" (see Server.h)

#ifdef _WIN32
    // Ctrl+C, Ctrl+Break and closing the console window (SIGTERM does not exist on Windows).
    platformInstallStopHandler(requestStop, shutdownFinished);
#else
    signal(SIGINT, onStopSignal);
    signal(SIGTERM, onStopSignal);
    // Closing the terminal / Termux session sends SIGHUP; the default action kills the process
    // without saving. Treat it like Ctrl+C, but keep "ignored" if it was started with nohup.
    if (signal(SIGHUP, onStopSignal) == SIG_IGN) signal(SIGHUP, SIG_IGN);
#endif
    thread(consoleReader).detach();
    cout << "[READY] Console commands: op <name>, deop <name>, gamemode <mode> <player>, give <player> <item> [amount], list, save, stop\n";

    auto lastAutosave = chrono::steady_clock::now();

    cout << "[READY] Join with Add Server -> address <this machine>, port "
         << config.port << " (TCP signaling; game data uses UDP " << config.webrtcPort << ")\n";

    while (running) {
        if (g_stopSignal) { running = false; break; }

        // Housekeeping that must happen even when nobody is sending anything.
        drainConsole();
        runDueGameTicks();               // the game clock: 20 ticks per second (Tick.h), every system moves one step per tick
        tickKicks();                     // close the connections of kicked players
        tickEntitySave();                // dropped items and falling blocks to disk
        mobs::tickMobSave();             // mobs to disk
        tickMapEntities();               // armor stands and paintings of an imported map, per player and chunk
        mobs::tickViewers();             // server mobs: shown and hidden per player, at most mob-updates-per-tick at a time
        auto now = chrono::steady_clock::now();
        if (now - lastAutosave >= chrono::seconds(getConfig().autosaveSeconds)) {
            saveAllPlayers();
            lastAutosave = now;
        }

        nethernet::NetEvent ev;
        // Wait for packets only until the next game tick is due, so ticks stay on time (at most 50 ms, never longer).
        if (!nethernet::popNetEvent(ev, ticking::msUntilNextTick(ticking::monotonicNs()))) {
            nethernet::reapStalePeers();
            continue;
        }

        const uint32_t ip = nethernet::connIdToIp(ev.connId);
        sockaddr_in addr = nethernet::connIdToAddr(ev.connId, ip);

        try {
            switch (ev.type) {
                case nethernet::NetEvent::Open: {
                    ClientState& st = getOrCreateClient(addr);
                    (void)st;
                    cout << "[NetherNet] Data channel open: conn " << ev.connId << " ("
                         << inet_ntoa(addr.sin_addr) << ")\n";
                    break;
                }
                case nethernet::NetEvent::Message: {
                    ClientState* st = findExistingClient(addr);
                    if (!st) break;  // late message from an already-closed connection
                    handleBedrockPacket(serverSocket, addr, *st, ev.data);
                    break;
                }
                case nethernet::NetEvent::Close: {
                    cout << "[NetherNet] Connection closed: conn " << ev.connId << "\n";
                    if (ClientState* leaving = findExistingClient(addr)) { rangedUse::cancelDraw(*leaving); crafting::returnItems(*leaving, false); savePlayerData(*leaving); }  // inventory, mode, position
                    removeClient(addr);  // fires the "player left" broadcast hook
                    nethernet::nethernetClose(ev.connId);
                    break;
                }
            }
        } catch (const std::exception& e) {
            // A malformed message must never take the whole server down.
            cout << "[ERROR] Dropped malformed message from conn " << ev.connId
                 << " (" << e.what() << ")\n";
        }
    }

    landAllFallingBlocksNow();           // blocks still in the air are placed on the ground, not lost
    ticking::save();                     // game time and time of day
    weather::save();
    furnace::saveAll();                  // cooking progress and contents
    brewing::saveAll();
    maps::saveAll();
    saveEntities();
    mobs::saveMobs();
    liquid::save();
    openables::save();                   // buttons still pressed
    saveAllPlayers();
    disconnectAllClients(68 /* Shutdown */, "Server closed");
    nethernet::stopNetherNet();
    cout << "[INFO] Server stopped.\n";
    serverSocket = -1;
    g_shutdownDone = true;
}

void stopServer() {
    cout << "[INFO] Stopping server...\n";
    running = false;
}
