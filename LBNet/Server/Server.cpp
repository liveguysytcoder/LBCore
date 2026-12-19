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
mutex g_consoleMutex;
deque<string> g_consoleLines;

void consoleReader() {
    string line;
    while (getline(cin, line)) {
        lock_guard<mutex> lock(g_consoleMutex);
        g_consoleLines.push_back(line);
    }
    // stdin closed (e.g. started with nohup): the server just keeps running without a console.
}

void drainConsole() {
    for (;;) {
        string line;
        {
            lock_guard<mutex> lock(g_consoleMutex);
            if (g_consoleLines.empty()) return;
            line = g_consoleLines.front();
            g_consoleLines.pop_front();
        }
        size_t a = line.find_first_not_of(" \t\r");
        if (a == string::npos) continue;
        runConsoleCommand(line.substr(a));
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
        tickFallingBlocks();             // gravity blocks in the air (20 Hz, no-op when none are falling)
        liquid::tick();                  // water and lava flow (20 Hz, only while something is flowing)
        survival::tick();                // health, hunger, drowning, fire (20 Hz)
        tickItemEntities();              // dropped items: physics, pickup, 5 minute despawn
        tickEntitySave();                // dropped items and falling blocks to disk
        tickMapEntities();               // armor stands and paintings of an imported map, per player and chunk
        auto now = chrono::steady_clock::now();
        if (now - lastAutosave >= chrono::seconds(getConfig().autosaveSeconds)) {
            saveAllPlayers();
            lastAutosave = now;
        }

        nethernet::NetEvent ev;
        if (!nethernet::popNetEvent(ev, (fallingBlocksActive() || itemEntitiesMoving() || liquid::busy()) ? 10 : 100)) {   // poll faster while blocks fall, for smooth motion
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
                    if (ClientState* leaving = findExistingClient(addr)) savePlayerData(*leaving);  // inventory, mode, position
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
    saveEntities();
    liquid::save();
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
