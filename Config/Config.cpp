#include "Config.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <cctype>

using namespace std;

static ServerConfig g_config;

static string trim(const string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

// Writes a complete, commented server.properties filled with the built-in
// defaults from ServerConfig. Called by loadConfig() when the file does not
// exist, so the first run always leaves an editable file next to the server.
// Returns false if the file could not be written (read-only folder, etc.).
static bool writeDefaultConfig(const string& path) {
    const ServerConfig d; // a fresh copy holding the built-in defaults
    ofstream out(path);
    if (!out.is_open()) return false;

    out << "# LBCore server config (generated automatically on first run).\n"
           "# Edit any value and restart the server -- no recompiling needed.\n"
           "# If this file is deleted, a new one with these defaults is generated.\n"
           "# If a key is missing, the server falls back to its built-in default.\n"
           "#\n"
           "# Any hosting target (home PC, Playit.gg/ngrok tunnel, Oracle/AWS/GCP\n"
           "# VPS) works with bind-address left at 0.0.0.0 -- that already means\n"
           "# \"accept connections from LAN, localhost, and the public internet at\n"
           "# once.\" Only change it if you deliberately want to restrict access\n"
           "# (e.g. 127.0.0.1 to block everything but local connections).\n"
           "\n"
        << "port=" << d.port << "\n"
        << "bind-address=" << d.bindAddress << "\n"
        << "motd=" << d.motd << "\n"
        << "\n"
           "# Just the world's NAME, not a path -- the server always creates/opens\n"
           "# it at worlds/<level-name> next to where you launch the server from.\n"
           "# It does NOT need to already exist: worlds/<level-name>/level.dat + db/\n"
           "# are generated automatically the first time the server starts.\n"
        << "level-name=" << d.levelName << "\n"
        << "# Vanilla map to serve (.mcworld or world folder). Read only.\n"
        << "import-world=" << d.importWorld << "\n"
        << "# Show paintings and armor stands (and item frame contents) of the imported map.\n"
        << "map-entities=" << (d.mapEntities ? "true" : "false") << "\n"
        << "\n"
           "# Game mode players join in: survival | creative | adventure | spectator\n"
           "# (or 0 | 1 | 2 | 6). Controls abilities, flying, block break/place and the\n"
           "# creative item menu, and is also what the server list shows.\n"
        << "gamemode=" << d.gamemode << "\n"
        << "# Most players online at once (1 or more). Operators can still join a full server.\n"
        << "max-players=" << d.maxPlayers << "\n"
        << "protocol-version=" << d.protocolVersion << "\n"
        << "version-name=" << d.versionName << "\n"
        << "game-version=" << d.gameVersion << "\n"
        << "\n"
           "# ---- NetherNet (Minecraft 26.60+ no longer uses RakNet) ----\n"
           "# `port` above is a TCP port: the HTTP signaling endpoint clients call first.\n"
           "# The actual game traffic then runs over WebRTC on UDP:\n"
           "#   webrtc-port == webrtc-port-end  -> ONE shared UDP port for every player\n"
           "#   webrtc-port <  webrtc-port-end  -> one port per player from that range\n"
           "# Forward/open BOTH: TCP <port> and UDP <webrtc-port>[-<webrtc-port-end>].\n"
        << "webrtc-port=" << d.webrtcPort << "\n"
        << "webrtc-port-end=" << d.webrtcPortEnd << "\n"
        << "# Your public IPv4 (needed when hosting behind a router/NAT or on a VPS with a\n"
           "# private interface address). Leave empty for LAN-only.\n"
        << "public-ip=" << d.publicIp << "\n"
        << "\n"
           "# Registers /help /list /pos /version. Set to false to send the original empty command list.\n"
        << "enable-commands=" << (d.enableCommands ? "true" : "false") << "\n"
        << "\n"
           "# ---- Permissions & player data ----\n"
           "# Players who are operators from the start (comma separated names or XUIDs). They can use\n"
           "# /gamemode, /give, /op and /deop. Afterwards manage operators with /op and /deop (saved in\n"
           "# permissions.json); you can also type commands straight into the server console.\n"
           "# Put your own gamertag here, e.g. operators=Steve  (empty = nobody is an operator yet).\n"
        << "operators=" << d.operators << "\n"
        << "# Everyone else: visitor | member | operator\n"
        << "default-player-permission-level=" << d.defaultPermission << "\n"
        << "\n# Lobby protection: only operators can break/place blocks, use containers (chests, furnaces,\n"
           "# ...) or change/damage decorations (item frames, armor stands, paintings). Everyone else can\n"
           "# only look. Set to false to let every player build.\n"
        << "lobby-protection=" << (d.lobbyProtection ? "true" : "false") << "\n"
        << "\n# crafting=false: no recipes are sent to players and crafting does nothing (inventory grid and crafting table).\n"
        << "crafting=" << (d.crafting ? "true" : "false") << "\n"
        << "\n# Day and night: auto = follow the map's gamerule (on when the map has none), true = the day always runs, false = time stands still.\n"
        << "daylight-cycle=" << (d.daylightCycle < 0 ? "auto" : (d.daylightCycle ? "true" : "false")) << "\n"
        << "# Rain and thunder: auto = follow the map's gamerule (on when the map has none), true = the weather changes by itself,\n"
           "# false = it only changes with /weather.\n"
        << "weather-cycle=" << (d.weatherCycle < 0 ? "auto" : (d.weatherCycle ? "true" : "false")) << "\n"
        << "# false: players keep the game mode they left with. true: always reset to `gamemode=` on join.\n"
        << "force-gamemode=" << (d.forceGamemode ? "true" : "false") << "\n"
        << "# How often (seconds) every online player's inventory/position is saved.\n"
        << "autosave-interval=" << d.autosaveSeconds << "\n"
        << "\n# Whitelist: true = only players in whitelist.json (and operators) can join. Manage it with\n"
           "# /whitelist add|remove|list <player>. Bans are kept in banned-players.json (/ban, /unban, /banlist).\n"
        << "white-list=" << (d.whitelist ? "true" : "false") << "\n"
        << "# Message every player sees when they join. {player} {online} {max} are filled in, \\n starts a\n"
           "# new line. Leave empty for no message.\n"
        << "server-message=" << d.serverMessage << "\n"
        << "\n# Survival rules. damage=false: players take no damage and lose no hunger (for lobbies).\n"
           "# pvp=false: players cannot hurt each other. /kill (operators) always works.\n"
           "# keep-inventory=true: a player who dies keeps their items.\n"
        << "damage=" << (d.damage ? "true" : "false") << "\n"
        << "pvp=" << (d.pvp ? "true" : "false") << "\n"
        << "keep-inventory=" << (d.keepInventory ? "true" : "false") << "\n"
        << "\n# Vanilla water and lava flow. Liquids that come with a map stay still until a block next to them changes.\n"
        << "liquid-flow=" << (d.liquidFlow ? "true" : "false") << "\n"
        << "# Most liquid updates per game tick (1-512). Lower = easier on the phone, slower flow.\n"
        << "liquid-updates-per-tick=" << d.liquidUpdatesPerTick << "\n"
        << "\n# Most server mobs at once, all dimensions together (0-1000, 0 = none can be spawned).\n"
        << "max-mobs=" << d.maxMobs << "\n"
        << "# Most mob show/hide updates per tick over all players (1-512). Lower = easier on the phone.\n"
        << "mob-updates-per-tick=" << d.mobUpdatesPerTick << "\n"
        << "# false = mobs do not wander (they still flee when hurt, fall and float).\n"
        << "mob-wander=" << (d.mobWander ? "true" : "false") << "\n"
        << "# Most mobs moved per game tick (1-1000). Above this they take turns and move more slowly.\n"
        << "mob-physics-per-tick=" << d.mobPhysicsPerTick << "\n"
        << "# Path searches per game tick (0 = no pathfinding), places examined per search, longest path in blocks.\n"
        << "mob-path-searches-per-tick=" << d.mobPathSearchesPerTick << "\n"
        << "mob-path-max-nodes=" << d.mobPathMaxNodes << "\n"
        << "mob-path-max-length=" << d.mobPathMaxLength << "\n"
        << "# true = mobs walking a path go through doors that open by hand (players see the door open and shut).\n"
        << "mob-open-doors=" << (d.mobOpenDoors ? "true" : "false") << "\n"
        << "# Farm animals appear near players on grass, in daylight or torch light, and leave again.\n"
        << "natural-spawning=" << (d.naturalSpawning ? "true" : "false") << "\n"
        << "# Most naturally spawned mobs at once (max-mobs still applies).\n"
        << "natural-mob-cap=" << d.naturalMobCap << "\n"
        << "# Natural mobs farther than this from every player are removed (32-256 blocks).\n"
        << "mob-despawn-distance=" << d.mobDespawnDistance << "\n"
        << "# Can non-operators hurt mobs? auto = as lobby-protection says, false = never, true = yes.\n"
        << "visitors-can-hurt-mobs=auto\n"
        << "# auto (the map's own setting, else normal), peaceful, easy, normal or hard.\n"
        << "difficulty=auto\n"
        << "# true: a map's own mobs of supported types are loaded the first time it is served.\n"
        << "import-map-mobs=true\n"
        << "\n# Console output. true = show every debug line. false = quiet console: only players joining and leaving,\n"
           "# chat, and your console commands. lbcore.log.txt always keeps everything. Switch while running by typing\n"
           "# debug on / debug off into the console.\n"
        << "debug-logs=" << (d.debugLogs ? "true" : "false") << "\n";
    return out.good();
}

void loadConfig(const string& path) {
    ifstream file(path);

    if (!file.is_open()) {
        if (writeDefaultConfig(path)) {
            cout << "[Config] No " << path << " found - generated one with the default settings."
                 << " Edit it and restart to change them.\n";
            file.open(path);
        } else {
            cout << "[Config] No " << path << " found and it could not be created here - "
                 << "using built-in defaults (port " << g_config.port
                 << ", bind " << g_config.bindAddress << ")\n";
        }
        if (!file.is_open()) return;
    }

    string line;
    int lineNumber = 0;

    while (getline(file, line)) {
        lineNumber++;
        string trimmed = trim(line);

        // Skip blank lines and comments
        if (trimmed.empty() || trimmed[0] == '#') continue;

        size_t eq = trimmed.find('=');
        if (eq == string::npos) {
            cout << "[Config] Ignoring malformed line " << lineNumber
                 << " in " << path << " (no '=')\n";
            continue;
        }

        string key = trim(trimmed.substr(0, eq));
        string value = trim(trimmed.substr(eq + 1));

        try {
            if (key == "port") {
                g_config.port = static_cast<unsigned short>(stoi(value));
            } else if (key == "bind-address") {
                g_config.bindAddress = value;
            } else if (key == "motd") {
                g_config.motd = value;
            } else if (key == "import-world") {
                g_config.importWorld = value;
            } else if (key == "map-entities") {
                g_config.mapEntities = (value == "true" || value == "1" || value == "yes");
            } else if (key == "level-name") {
                g_config.levelName = value;
            } else if (key == "gamemode") {
                g_config.gamemode = value;
            } else if (key == "max-players") {
                g_config.maxPlayers = stoi(value);
                if (g_config.maxPlayers < 1) g_config.maxPlayers = 1;       // 0 or less would lock everybody out
                if (g_config.maxPlayers > 1000) g_config.maxPlayers = 1000;
            } else if (key == "protocol-version") {
                g_config.protocolVersion = stoi(value);
            } else if (key == "version-name") {
                g_config.versionName = value;
            } else if (key == "game-version") {
                g_config.gameVersion = value;
            } else if (key == "webrtc-port") {
                g_config.webrtcPort = static_cast<unsigned short>(stoi(value));
                if (g_config.webrtcPortEnd < g_config.webrtcPort)
                    g_config.webrtcPortEnd = g_config.webrtcPort;
            } else if (key == "webrtc-port-end") {
                g_config.webrtcPortEnd = static_cast<unsigned short>(stoi(value));
            } else if (key == "public-ip") {
                g_config.publicIp = value;
            } else if (key == "operators") {
                g_config.operators = value;
            } else if (key == "default-player-permission-level") {
                g_config.defaultPermission = value;
            } else if (key == "daylight-cycle") {
                if (value == "auto") g_config.daylightCycle = -1;
                else g_config.daylightCycle = (value == "false" || value == "0" || value == "no" || value == "off") ? 0 : 1;
            } else if (key == "weather-cycle") {
                if (value == "auto") g_config.weatherCycle = -1;
                else g_config.weatherCycle = (value == "false" || value == "0" || value == "no" || value == "off") ? 0 : 1;
            } else if (key == "crafting") {
                g_config.crafting = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "lobby-protection") {
                g_config.lobbyProtection = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "white-list" || key == "allow-list") {
                g_config.whitelist = (value == "true" || value == "1" || value == "yes" || value == "on");
            } else if (key == "server-message") {
                g_config.serverMessage = value.size() > 1000 ? value.substr(0, 1000) : value;
            } else if (key == "debug-logs" || key == "debug") {
                g_config.debugLogs = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "damage") {
                g_config.damage = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "pvp") {
                g_config.pvp = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "keep-inventory") {
                g_config.keepInventory = (value == "true" || value == "1" || value == "yes" || value == "on");
            } else if (key == "force-gamemode") {
                g_config.forceGamemode = (value == "true" || value == "1");
            } else if (key == "autosave-interval") {
                int v = stoi(value);
                g_config.autosaveSeconds = v < 5 ? 5 : v;
            } else if (key == "liquid-flow") {
                g_config.liquidFlow = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "liquid-updates-per-tick") {
                int v = stoi(value);
                g_config.liquidUpdatesPerTick = v < 1 ? 1 : (v > 512 ? 512 : v);
            } else if (key == "max-mobs") {
                int v = stoi(value);
                g_config.maxMobs = v < 0 ? 0 : (v > 1000 ? 1000 : v);
            } else if (key == "mob-updates-per-tick") {
                int v = stoi(value);
                g_config.mobUpdatesPerTick = v < 1 ? 1 : (v > 512 ? 512 : v);
            } else if (key == "mob-path-searches-per-tick") {
                const int v = std::stoi(value);
                g_config.mobPathSearchesPerTick = v < 0 ? 0 : (v > 50 ? 50 : v);
            } else if (key == "mob-path-max-nodes") {
                const int v = std::stoi(value);
                g_config.mobPathMaxNodes = v < 16 ? 16 : (v > 5000 ? 5000 : v);
            } else if (key == "mob-path-max-length") {
                const int v = std::stoi(value);
                g_config.mobPathMaxLength = v < 2 ? 2 : (v > 200 ? 200 : v);
            } else if (key == "mob-open-doors") {
                g_config.mobOpenDoors = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "natural-spawning") {
                g_config.naturalSpawning = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "natural-mob-cap") {
                const int v = std::stoi(value);
                g_config.naturalMobCap = v < 0 ? 0 : (v > 200 ? 200 : v);
            } else if (key == "mob-despawn-distance") {
                const int v = std::stoi(value);
                g_config.mobDespawnDistance = v < 32 ? 32 : (v > 256 ? 256 : v);
            } else if (key == "visitors-can-hurt-mobs") {
                if (value == "true" || value == "1" || value == "yes" || value == "on") g_config.visitorsCanHurtMobs = 1;
                else if (value == "false" || value == "0" || value == "no" || value == "off") g_config.visitorsCanHurtMobs = 0;
                else g_config.visitorsCanHurtMobs = -1;
            } else if (key == "difficulty") {
                if (value == "peaceful" || value == "0") g_config.difficulty = 0;
                else if (value == "easy" || value == "1") g_config.difficulty = 1;
                else if (value == "normal" || value == "2") g_config.difficulty = 2;
                else if (value == "hard" || value == "3") g_config.difficulty = 3;
                else g_config.difficulty = -1;
            } else if (key == "import-map-mobs") {
                g_config.importMapMobs = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "mob-wander") {
                g_config.mobWander = !(value == "false" || value == "0" || value == "no" || value == "off");
            } else if (key == "mob-physics-per-tick") {
                int v = stoi(value);
                g_config.mobPhysicsPerTick = v < 1 ? 1 : (v > 1000 ? 1000 : v);
            } else if (key == "enable-commands") {
                g_config.enableCommands = (value == "true" || value == "1" || value == "yes");
            } else {
                cout << "[Config] Unknown key '" << key << "' on line "
                     << lineNumber << " - ignored\n";
            }
        } catch (const exception& e) {
            cout << "[Config] Bad value for '" << key << "' on line "
                 << lineNumber << " - keeping default\n";
        }
    }

    cout << "[Config] Loaded " << path << " -> port " << g_config.port
         << ", bind " << g_config.bindAddress << ", motd \""
         << g_config.motd << "\"\n";
}

const ServerConfig& getConfig() {
    return g_config;
}
