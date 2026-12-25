#pragma once
#include <string>

// All the settings that used to be hardcoded across Server.cpp and
// ServerManager.cpp, now in one place so a new hosting target only
// means editing server.properties, never recompiling.
struct ServerConfig {
    unsigned short port = 19132;

    // "0.0.0.0" (the default) means "listen on every network interface" -
    // LAN, localhost, AND the public internet, all at the same time. This
    // is already correct for every hosting target (home PC, VPS, tunnel)
    // and does NOT need to change between "local" and "public" - that's
    // handled by the router/firewall/tunnel in front of the socket, not
    // by this address. Only override it (e.g. to "127.0.0.1") if you
    // deliberately want to block everything except local connections.
    std::string bindAddress = "0.0.0.0";

    std::string motd = "LBCore Bedrock Server";

    // This is just the world's NAME, not a path. The actual folder that
    // gets created/opened on disk is always "worlds/<levelName>" (see
    // executer.cpp) — matching the PocketMine/most-server-software
    // convention of one top-level "worlds" directory holding every
    // world, rather than dumping world folders next to the executable.
    std::string levelName = "World";
    // A .mcworld file or extracted world folder to serve. Read only; never modified.
    std::string importWorld = "";
    // Show the item frames' items, paintings and armor stands of an imported map. Switch off if a
    // client ever has trouble with them; the rest of the map is unaffected.
    bool mapEntities = true;
    std::string gamemode = "Survival";
    int maxPlayers = 10;
    int protocolVersion = 2259;
    std::string versionName = "26.70";
    // Sent as Base Game Version / Game Version in StartGame + ResourcePackStack.
    // Protocol 2259 is 1.26.70 (preview 24); 2225 covered 26.60 - 26.66. Configurable.
    std::string gameVersion = "1.26.70";

    // ---- NetherNet transport (replaces RakNet since 26.60) ----
    // Signaling is plain HTTP over TCP on `port` (above). The game data itself
    // then flows over WebRTC, which needs UDP. When webrtcPort == webrtcPortEnd
    // every player shares ONE UDP port (ICE UDP mux) -- easiest to forward.
    // If they differ, each connection takes a port from that range instead.
    unsigned short webrtcPort = 19132;
    unsigned short webrtcPortEnd = 19132;
    // Public (internet-facing) IPv4 address of this machine. A server behind
    // NAT only knows its private address, which remote players cannot reach,
    // so this address is added to the WebRTC answer as an extra candidate.
    // Leave empty for LAN-only play.
    std::string publicIp = "";

    // ---- permissions / player data ----
    // Comma-separated player names (or XUIDs) that are made operators the first
    // time the server starts with them. Afterwards /op and /deop manage the
    // list (stored in permissions.json), so removing someone here does nothing.
    std::string operators = "";
    // Permission level of players who are not on the list: visitor | member | operator.
    std::string defaultPermission = "member";
    // true: every join resets the player to the `gamemode=` default instead of
    // restoring the mode they had when they left.
    bool forceGamemode = false;
    // Seconds between automatic saves of all online players (inventory etc.).
    int autosaveSeconds = 30;

    // Lobby protection: players who are not operators cannot break or place blocks, use containers
    // or change/damage decorations. Operators are never restricted. See LBBNet/Server/Protection.h.
    bool lobbyProtection = true;
    int weatherCycle = -1;         // -1 follow the map's doweathercycle (default on), 0 off, 1 on
    int daylightCycle = -1;        // -1 follow the map's gamerule (vanilla default: on), 0 off, 1 on
    bool crafting = true;          // crafting=false: no recipes are sent and no craft is accepted

    // ---- access ----
    // white-list=true: only players on whitelist.json (and operators) can join. See LBBNet/Server/Access.h.
    bool whitelist = false;
    // Chat message every player gets when joining. {player} {online} {max} are filled in, "\n" starts a new
    // line, empty switches the message off.
    std::string serverMessage = "Welcome to the server, {player}! Players online: {online}/{max}";

    // Survival rules. damage=false: nobody takes damage or loses hunger (lobbies); pvp=false: players cannot
    // hurt each other. /kill still works. keep-inventory: a player who dies keeps the inventory.
    // See LBBNet/Server/Survival.h.
    bool damage = true;
    bool pvp = true;
    bool keepInventory = false;

    // Vanilla water and lava (flow, infinite water, obsidian, waterlogging, buckets). See docs/LIQUIDS.md.
    bool liquidFlow = true;
    // Most flow updates per game tick; the rest wait for the next tick. Lower it if the phone lags.
    int liquidUpdatesPerTick = 32;

    // Server mobs (World/Mobs.h). max-mobs: most mobs that can exist in all dimensions together (0 = none can be
    // spawned). mob-updates-per-tick: most mob show/hide packets sent per tick, over all players.
    int maxMobs = 50;
    int mobUpdatesPerTick = 20;
    // mob-wander=false: mobs do not wander (they still flee when hurt, fall and float). mob-physics-per-tick: most mobs moved in one
    // game tick; with more mobs than this they take turns, so they move more slowly.
    bool mobWander = true;
    int mobPhysicsPerTick = 50;
    // Paths (World/MobPath.h): searches per game tick over all mobs (0 = no pathfinding), most places one search
    // examines, longest path in blocks, and whether a mob on a path goes through doors that open by hand.
    int mobPathSearchesPerTick = 1;
    int mobPathMaxNodes = 400;
    int mobPathMaxLength = 48;
    bool mobOpenDoors = true;
    // Natural spawning and despawning of farm animals near players. naturalMobCap counts only natural mobs.
    bool naturalSpawning = true;
    int naturalMobCap = 16;
    int mobDespawnDistance = 96;
    // Whether non-operators can hurt mobs: -1 follow lobbyProtection, 0 no, 1 yes.
    int visitorsCanHurtMobs = -1;
    // -1 follow the map's level.dat (normal when it has none), 0 peaceful, 1 easy, 2 normal, 3 hard.
    int difficulty = -1;
    // The first time a map is served, its own mobs of supported types are copied into the server's mob save.
    bool importMapMobs = true;

    // Registers the built-in commands (/help /list /pos /version) in
    // AvailableCommands. Set to false to send the original empty command list.
    bool enableCommands = true;

    // Console output. true: every line is shown on the console (what the server always did).
    // false: quiet console, only joins, leaves, chat and console commands. The log file lbcore.log.txt keeps
    // everything either way. Switch at runtime by typing  debug on  /  debug off  into the console.
    bool debugLogs = true;
};

// Reads key=value pairs from a properties file (default:
// "server.properties", looked up relative to the working directory the
// server is launched from). Missing file or missing keys silently fall
// back to the defaults above, so the server always starts. Call this
// once, early in main(), before start()/LBStart()/LBBStart().
void loadConfig(const std::string& path = "server.properties");

// Read-only access to whatever was loaded (or the defaults, if
// loadConfig() was never called or found nothing).
const ServerConfig& getConfig();
