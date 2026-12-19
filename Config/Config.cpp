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
        << "# false: players keep the game mode they left with. true: always reset to `gamemode=` on join.\n"
        << "force-gamemode=" << (d.forceGamemode ? "true" : "false") << "\n"
        << "# How often (seconds) every online player's inventory/position is saved.\n"
        << "autosave-interval=" << d.autosaveSeconds << "\n"
        << "\n# Survival rules. damage=false: players take no damage and lose no hunger (for lobbies).\n"
           "# pvp=false: players cannot hurt each other. /kill (operators) always works.\n"
           "# keep-inventory=true: a player who dies keeps their items.\n"
        << "damage=" << (d.damage ? "true" : "false") << "\n"
        << "pvp=" << (d.pvp ? "true" : "false") << "\n"
        << "keep-inventory=" << (d.keepInventory ? "true" : "false") << "\n"
        << "\n# Vanilla water and lava flow. Liquids that come with a map stay still until a block next to them changes.\n"
        << "liquid-flow=" << (d.liquidFlow ? "true" : "false") << "\n"
        << "# Most liquid updates per game tick (1-512). Lower = easier on the phone, slower flow.\n"
        << "liquid-updates-per-tick=" << d.liquidUpdatesPerTick << "\n";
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
            } else if (key == "lobby-protection") {
                g_config.lobbyProtection = !(value == "false" || value == "0" || value == "no" || value == "off");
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
