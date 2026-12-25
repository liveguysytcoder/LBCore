#include "LBBNet/Server/Weather.h"
#include "LBBNet/Server/MapData.h"
#include "LBBNet/Server/Tick.h"
#include "LBBNet/Server/FurnaceUI.h"
#include "LBBNet/Server/BrewingUI.h"
#include "LBBNet/World/WorldEdits.h"
#include "LBBNet/World/Gravity.h"
#include "LBBNet/World/Liquids.h"
#include "LBBNet/World/Openables.h"
#include "LBBNet/World/EntitySave.h"
#include "LBBNet/World/WorldState.h"
#include "LBBNet/Server/Permissions.h"
#include "LBBNet/Server/PlayerData.h"
#include "LBBNet/World/ImportedWorld.h"
#include "LBBNet/World/MapEntities.h"
#include "LBBNet/World/MobSave.h"
#include "LBBNet/World/SpawnPoint.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include "LBBNet/Server/Access.h"
#include "LBNet/Server/ServerManager.h"
#include "LBBNet/Server/ServerManager.h"
#include "LBBNet/Packets/Encryption.h"
#include "LBBNet/World/WorldStorage.h"
#include "LBBNet/World/RealChunkKeys.h"
#include "Logging/Logger.h"
#include "Config/Config.h"
#include "LBNet/Platform.h"

int main() {
    platformInit(); // Winsock + UTF-8 console on Windows; does nothing elsewhere

    // Must run before anything else prints — it takes over std::cout so
    // every line from here on is also written to lbcore.log.txt (which is
    // truncated first, so it only ever holds this run's output).
    initLogger();

    // Reads server.properties (port, bind-address, motd, etc) if present
    // next to the executable; falls back to built-in defaults otherwise.
    // Must run before LBStart(), since Server.cpp reads the port/bind
    // address from this at bind() time.
    loadConfig();

    // Console view: all debug lines, or only joins / leaves / chat / console commands (debug-logs=false).
    // The log file is not affected. Type "debug on" / "debug off" into the console to switch while running.
    setDebugLogs(getConfig().debugLogs);
    cout << "[Server] LBCore is starting. Debug logs are " << (getConfig().debugLogs ? "ON" : "OFF (quiet console)")
         << " - type \"debug " << (getConfig().debugLogs ? "off" : "on") << "\" to switch, \"help\" for commands\n";

    // Needed before the first client can log in — real (Xbox Live signed
    // in, online) clients go through the encryption handshake right after
    // Login, which needs this key pair. See LBBNet/Packets/Encryption.h.
    generateServerKeyPair();

    // Every world lives under a top-level "worlds/" folder, named after
    // level-name from server.properties (default "World") — e.g.
    // "worlds/World", or "worlds/MySurvivalMap" if you changed it. Same
    // convention as PocketMine and most other server software, instead
    // of dumping a world folder directly next to the executable.
    string worldPath = "worlds/" + getConfig().levelName;

    // Map import: `import-world=`, else worlds/<level-name>.mcworld, else a vanilla world folder
    // dropped in as worlds/<level-name>. The map is only read; LBCore's own data for it goes
    // into a separate folder.
    string mapSource = getConfig().importWorld;
    if (mapSource.empty() && ifstream(worldPath + ".mcworld").good()) mapSource = worldPath + ".mcworld";
    if (mapSource.empty() && isVanillaWorldFolder(worldPath)) mapSource = worldPath;
    // A vanilla world folder (they carry levelname.txt) that could not be imported must not be
    // opened as LBCore's own storage, because that would write into it.
    if (mapSource.empty() && ifstream(worldPath + "/levelname.txt").good()) {
        cout << "[Import] ERROR: " << worldPath << " looks like a vanilla world but no chunks could be read from it. "
                "Not touching it.\n";
        platformShutdown();
        return 1;
    }
    while (mapSource.size() > 1 && (mapSource.back() == '/' || mapSource.back() == '\\')) mapSource.pop_back();
    vector<mobs::MapMob> mapMobs;
    if (!mapSource.empty()) {
        const string stem = filesystem::path(mapSource).stem().string();
        worldPath = "worlds/" + getConfig().levelName + "_import_" + stem;
        applyPendingReset(worldPath, mapSource);
        mapSource = prepareWorkingMap(mapSource, worldPath);
        try {
            loadImportedWorld(mapSource);
        } catch (const exception& e) {
            cout << "[Import] ERROR: cannot load \"" << mapSource << "\": " << e.what() << "\n";
            platformShutdown();
            return 1;
        }
        {
            ImportedEntityRecords entityRecords = takeImportedEntityRecords();   // always released, shown only if enabled
            mapMobs = mobs::parseMapMobs(entityRecords);
            if (getConfig().mapEntities) loadMapEntities(std::move(entityRecords));
            else cout << "[MapEntities] disabled by map-entities=false\n";
        }
        cout << "[Import] Server data for this map is kept in " << worldPath << "\n";
    }

    // Checked BEFORE openOrCreateWorld touches anything, so this reflects
    // whether a world was already sitting here (e.g. a real/downloaded
    // vanilla map you dropped in) as opposed to one LBCore itself
    // generated on a previous run.
    if (mapSource.empty()) applyPendingReset(worldPath, "");
    bool worldAlreadyExisted = worldFolderExists(worldPath);

    // Stage 1 diagnostic (see RealChunkKeys.h): only meaningful for a
    // world that already existed before this run -- LBCore's own freshly
    // generated worlds correctly have zero real chunk keys (they use
    // WorldStorage.cpp's own separate key scheme instead), so scanning a
    // brand new one would just be log noise. Drop a real/downloaded
    // vanilla world folder in as worlds/<levelName>/ and check
    // lbcore.log.txt after startup to see what this finds.
    //
    // MUST run BEFORE openOrCreateWorld() below, not after: LevelDB only
    // allows one open handle on a given database directory at a time
    // (it takes an exclusive lock file). openOrCreateWorld() opens and
    // holds its handle for the server's entire runtime, so a second,
    // independent open here -- if it ran afterward -- would always fail
    // with "already held by process". This diagnostic is read-only and
    // opens/closes its own short-lived handle, so it only works while
    // nothing else has the directory open yet.
    if (worldAlreadyExisted && !importedWorldActive()) {
        scanAndReportWorldChunkKeys(worldPath);
    }

    // Generates a fresh world (level.dat + leveldb chunk database) ONLY
    // if worlds/<levelName>/ doesn't already exist; otherwise opens what's
    // already there instead of touching it. See LBBNet/World/WorldStorage.h
    // for exactly what "opens what's already there" does and doesn't cover
    // for a real/downloaded vanilla map. makeDirs() creates "worlds/"
    // itself too if this is a genuinely first run. Must run before
    // LBBStart(), since chunk sends (LevelChunkPacket.cpp) read/write
    // through this from the moment the first client spawns. This opens
    // and HOLDS the leveldb handle for the rest of the process's life --
    // must run after the diagnostic scan above, never before.
    openOrCreateWorld(worldPath, getConfig().levelName,
                       /*spawnX=*/0, /*spawnY=*/4, /*spawnZ=*/0);
    loadBlockEdits(worldPath);
    liquid::load(worldPath);   // waterlogging + unfinished flow; must come after loadBlockEdits // restore placed/broken blocks from worlds/<level>/block_edits.bin
    openables::load(worldPath);  // buttons that were still pressed
    loadBlockData(worldPath);
    maps::load(worldPath);
    settleLooseGravityBlocksNow(); // saved sand/gravel/... floating in mid-air drops to the ground
    // Where players join and respawn: level.dat's spawn, or the nearest safe spot. After the block edits are
    // loaded, so a spawn players built over or dug out is judged as it is now.
    initWorldSpawn(worldPath, [](int32_t x, int32_t y, int32_t z) { return trueBlockAt(x, y, z); }, chunkHasEdits);

    // Who is an operator (permissions.json + `operators=`), and where players' inventories
    // are saved (worlds/<level>/players/). Both must be ready before the first login.
    perm::load();
    joinrules::load();          // whitelist.json, banned-players.json
    furnace::installHooks(); // a broken furnace drops what is inside
    furnace::setPlayerSaveHook([](const ClientState& st) { savePlayerData(st); });
    brewing::installHooks();
    brewing::setPlayerSaveHook([](const ClientState& st) { savePlayerData(st); });
    initPlayerData(worldPath);
    ticking::load(worldPath);            // game time, time of day and the day-cycle rule
    weather::load(worldPath);
    loadEntities(worldPath); // dropped items and falling blocks from the last run
    mobs::loadMobs(worldPath, std::move(mapMobs), getConfig().importMapMobs);

    LBBStart();
    cout << "[Server] Ready. Listening on port " << getConfig().port << " (max " << getConfig().maxPlayers << " players)\n";
    LBStart();
    platformShutdown();
    return 0;
}