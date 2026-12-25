cmake_minimum_required(VERSION 3.14)

# MSVC only: choose the C runtime with CMAKE_MSVC_RUNTIME_LIBRARY (policy CMP0091, CMake 3.15+).
# Without it that variable is ignored and everything is built /MD, which does not link against
# vcpkg's static-CRT triplet (x64-windows-static). The DEFAULT variable also covers the
# dependencies built from source below, whose own cmake_minimum_required() would reset the policy.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)

project(Lbcore LANGUAGES CXX)

# Manual configure on Windows with a "-static" vcpkg triplet and no preset: match the CRT to it.
if(MSVC AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND VCPKG_TARGET_TRIPLET MATCHES "-static$")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Release by default (single-config generators only: Makefiles, Ninja).
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
# libdatachannel and leveldb-mcpe are the two dependencies that distributions
# do not ship. With LBCORE_FETCH_DEPS=ON (default) a missing one is downloaded
# (git) and built from source, statically, during configure. zlib and
# OpenSSL 3 always come from the system.
option(LBCORE_FETCH_DEPS "Download and build leveldb-mcpe / libdatachannel if they are not found" ON)
option(LBCORE_BUILD_TESTS "Build the CTest unit tests (tools/test_itemstack.cpp)" ON)

# Termux / custom builds: -DLEVELDB_ROOT=/path/to/leveldb-mcpe (a checkout whose
# build output is in build/ or lib/, or an install prefix). Pointing
# -DCMAKE_PREFIX_PATH at it works as well.
set(LEVELDB_ROOT "" CACHE PATH "Prefix or checkout of Mojang's leveldb-mcpe fork (disables fetching it)")

# leveldb-mcpe is fetched from the Amulet-Team fork (Mojang's own repo is gone).
# It MUST be pinned to one exact 40-character commit hash (see section 7).
# No default is set on purpose: the hash has to be looked up and checked by a
# person who can reach GitHub.
set(LBCORE_LEVELDB_REPO "https://github.com/Amulet-Team/leveldb-mcpe.git" CACHE STRING "leveldb-mcpe git repository")
set(LBCORE_LEVELDB_COMMIT "4846fc72c7eda860b1bcf6efc58920a9273da928" CACHE STRING "Exact commit hash of the leveldb-mcpe fork to fetch")

# libdatachannel release tag (0.22.3+ is required: earlier ones ignore BUILD_SHARED_LIBS).
set(LBCORE_LIBDATACHANNEL_REPO "https://github.com/paullouisageneau/libdatachannel.git" CACHE STRING "libdatachannel git repository")
set(LBCORE_LIBDATACHANNEL_TAG "v0.22.6" CACHE STRING "libdatachannel git tag to fetch")

# ---------------------------------------------------------------------------
# 1. Include directories
# ---------------------------------------------------------------------------
include_directories(
    .
    LBNet
    LBNet/NetherNet
    LBNet/Server
    LBBNet
    LBBNet/Packets
    LBBNet/Server
    Logging
    Config
)

# 2. Collect source files
file(GLOB_RECURSE LBNET_SOURCES "LBNet/*.cpp")
file(GLOB_RECURSE LBBNET_SOURCES "LBBNet/*.cpp")
file(GLOB_RECURSE LOGGING_SOURCES "Logging/*.cpp")
file(GLOB_RECURSE CONFIG_SOURCES "Config/*.cpp")

# 3. Create the final source list including executer.cpp
set(ALL_SOURCES
    executer.cpp
    ${LBNET_SOURCES}
    ${LBBNET_SOURCES}
    ${LOGGING_SOURCES}
    ${CONFIG_SOURCES}
)

# 4. Create the single executable
add_executable(LBCore ${ALL_SOURCES})

# Warnings stay on for our own code (not for the fetched dependencies).
function(lbcore_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()
lbcore_enable_warnings(LBCore)

# Windows (MSVC): macros that keep <windows.h> from breaking std::min/max and OpenSSL's headers,
# silence the CRT/Winsock deprecation warnings, UTF-8 source and execution character set,
# and /bigobj for the big generated data files. Applied to our own targets only.
function(lbcore_windows_settings target)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN NOCRYPT
            _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
        if(MSVC)
            target_compile_options(${target} PRIVATE /utf-8 /bigobj /MP)
        endif()
    endif()
endfunction()
lbcore_windows_settings(LBCore)
if(WIN32)
    # ws2_32: sockets. crypt32: static OpenSSL (certificate store). iphlpapi, bcrypt: libdatachannel's
    # ICE (libjuice). Duplicates of what the imported targets already carry are harmless.
    target_link_libraries(LBCore PRIVATE ws2_32 crypt32 iphlpapi bcrypt)
endif()

find_package(Threads REQUIRED)

# 5. zlib (used by LBBNet/Packets/Compression.cpp) -- from the system
find_package(ZLIB REQUIRED)

# 6. OpenSSL 3 libcrypto (EC keygen/ECDSA in LBNet/NetherNet/Identity.cpp and
#    LBBNet/Packets/Encryption.cpp) -- from the system
find_package(OpenSSL 3.0 REQUIRED)
target_link_libraries(LBCore PRIVATE OpenSSL::Crypto)

# Used when a dependency is built from source below: CMake 4 refuses projects
# that still say cmake_minimum_required(VERSION <3.5), which includes some
# submodules of libdatachannel; this lifts that limit (older CMake ignores it).
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# 6b. NetherNet transport (Minecraft 26.60+): WebRTC via libdatachannel
#     (ICE + DTLS + SCTP data channels). A system install is used if CMake finds
#     one (-DCMAKE_PREFIX_PATH=/path/to/prefix or -DLibDataChannel_DIR=... for a
#     non-standard location); otherwise it is built from source, statically,
#     without media, websocket, examples or tests.
find_package(LibDataChannel CONFIG QUIET)
if(TARGET LibDataChannel::LibDataChannel)
    message(STATUS "libdatachannel: using the installed copy (${LibDataChannel_DIR})")
    set(LBCORE_RTC_TARGET LibDataChannel::LibDataChannel)
elseif(LBCORE_FETCH_DEPS)
    message(STATUS "libdatachannel: not found, fetching ${LBCORE_LIBDATACHANNEL_TAG} and building it statically")
    include(FetchContent)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(NO_MEDIA ON CACHE BOOL "" FORCE)
    set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
    set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
    set(NO_TESTS ON CACHE BOOL "" FORCE)
    FetchContent_Declare(lbcore_libdatachannel
        GIT_REPOSITORY ${LBCORE_LIBDATACHANNEL_REPO}
        GIT_TAG        ${LBCORE_LIBDATACHANNEL_TAG}
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(lbcore_libdatachannel)
    if(TARGET LibDataChannel::LibDataChannel)
        set(LBCORE_RTC_TARGET LibDataChannel::LibDataChannel)
    elseif(TARGET datachannel)
        set(LBCORE_RTC_TARGET datachannel)
    else()
        message(FATAL_ERROR "The fetched libdatachannel did not define a LibDataChannel::LibDataChannel or datachannel target.")
    endif()
else()
    message(FATAL_ERROR
        "libdatachannel not found. Install it, pass -DCMAKE_PREFIX_PATH=/path/to/prefix "
        "(or -DLibDataChannel_DIR=...), or configure with -DLBCORE_FETCH_DEPS=ON.")
endif()
target_link_libraries(LBCore PRIVATE ${LBCORE_RTC_TARGET} Threads::Threads)

# 7. leveldb: MUST be Mojang's leveldb-mcpe fork (it adds the zlib "raw"
#    compression Bedrock worlds use), NOT vanilla Google leveldb -- see
#    LBBNet/World/WorldStorage.h. Only its C API is used (leveldb/c.h).
#
#    Search order:
#      1. -DLEVELDB_ROOT=<dir> (include/ plus lib/, lib64/ or build/ below it),
#         then CMAKE_PREFIX_PATH and the system paths; the library name is
#         leveldb_mcpe (Amulet-Team's name) or leveldb;
#      2. LBCORE_FETCH_DEPS=ON: build the Amulet-Team fork from source, static,
#         at the commit given in LBCORE_LEVELDB_COMMIT.
#    A library found in step 1 is test-linked first; vanilla leveldb (e.g. the
#    distribution's libleveldb-dev) fails that check and is ignored.
set(LBCORE_LEVELDB_TARGET "")
set(_ldb_inc_hints "")
set(_ldb_lib_hints "")
if(LEVELDB_ROOT)
    set(_ldb_inc_hints ${LEVELDB_ROOT}/include)
    set(_ldb_lib_hints ${LEVELDB_ROOT}/lib ${LEVELDB_ROOT}/lib64 ${LEVELDB_ROOT}/build)
endif()
find_path(LEVELDB_INCLUDE_DIR NAMES leveldb/c.h HINTS ${_ldb_inc_hints})
find_library(LEVELDB_LIBRARY NAMES leveldb_mcpe leveldb HINTS ${_ldb_lib_hints})

if(LEVELDB_INCLUDE_DIR AND LEVELDB_LIBRARY)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES ${LEVELDB_INCLUDE_DIR})
    set(CMAKE_REQUIRED_LIBRARIES ${LEVELDB_LIBRARY} ZLIB::ZLIB Threads::Threads)
    unset(LBCORE_LEVELDB_IS_MCPE CACHE)
    check_cxx_source_compiles("
        #include <leveldb/c.h>
        int main() {
            leveldb_options_t* o = leveldb_options_create();
            leveldb_options_set_compression(o, leveldb_zlib_raw_compression);
            leveldb_options_destroy(o);
            return 0;
        }" LBCORE_LEVELDB_IS_MCPE)
    unset(CMAKE_REQUIRED_INCLUDES)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(LBCORE_LEVELDB_IS_MCPE)
        message(STATUS "leveldb-mcpe: using ${LEVELDB_LIBRARY}")
        add_library(lbcore_leveldb UNKNOWN IMPORTED)
        set_target_properties(lbcore_leveldb PROPERTIES
            IMPORTED_LOCATION "${LEVELDB_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LEVELDB_INCLUDE_DIR}"
            INTERFACE_LINK_LIBRARIES "ZLIB::ZLIB;Threads::Threads")
        set(LBCORE_LEVELDB_TARGET lbcore_leveldb)
    else()
        message(STATUS "leveldb: ${LEVELDB_LIBRARY} is not the leveldb-mcpe fork (no zlib raw compression); ignoring it")
        unset(LEVELDB_INCLUDE_DIR CACHE)
        unset(LEVELDB_LIBRARY CACHE)
    endif()
endif()

if(NOT LBCORE_LEVELDB_TARGET)
    if(LEVELDB_ROOT)
        message(FATAL_ERROR
            "LEVELDB_ROOT=${LEVELDB_ROOT} does not contain a usable leveldb-mcpe "
            "(need include/leveldb/c.h and libleveldb_mcpe.a/.so in lib/, lib64/ or build/).")
    elseif(NOT LBCORE_FETCH_DEPS)
        message(FATAL_ERROR
            "leveldb-mcpe (Mojang's fork, not vanilla leveldb) not found. Pass "
            "-DLEVELDB_ROOT=/path/to/leveldb-mcpe or -DCMAKE_PREFIX_PATH=..., or "
            "configure with -DLBCORE_FETCH_DEPS=ON.")
    elseif(NOT LBCORE_LEVELDB_COMMIT MATCHES "^[0-9a-fA-F]+$")
        message(FATAL_ERROR
            "leveldb-mcpe has to be fetched, but LBCORE_LEVELDB_COMMIT is not set. "
            "It must be the full 40-character hash of the commit you want, so that "
            "every build uses identical sources. Get the current one with:\n"
            "    git ls-remote ${LBCORE_LEVELDB_REPO} refs/heads/master\n"
            "and configure with -DLBCORE_LEVELDB_COMMIT=<hash> (or set it as the "
            "default in CMakeLists.txt, see docs/LINUX.md).")
    endif()
    message(STATUS "leveldb-mcpe: not found, fetching ${LBCORE_LEVELDB_COMMIT} and building it statically")
    include(FetchContent)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(LEVELDB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LEVELDB_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(lbcore_leveldb_mcpe
        GIT_REPOSITORY ${LBCORE_LEVELDB_REPO}
        GIT_TAG        ${LBCORE_LEVELDB_COMMIT}
    )
    add_library(zlibstatic INTERFACE)
    target_link_libraries(zlibstatic INTERFACE ZLIB::ZLIB)
    # The fork says add_library(leveldb_mcpe SHARED), which ignores BUILD_SHARED_LIBS. On Windows
    # that DLL exports none of the C API (leveldb_open, ...), so linking fails with LNK2019.
    # Download first, change SHARED to STATIC in the downloaded copy, then add it.
    if(POLICY CMP0169)
        cmake_policy(SET CMP0169 OLD)   # allow FetchContent_Populate (CMake 3.30+)
    endif()
    FetchContent_GetProperties(lbcore_leveldb_mcpe)
    if(NOT lbcore_leveldb_mcpe_POPULATED)
        FetchContent_Populate(lbcore_leveldb_mcpe)
    endif()
    set(_ldb_cml "${lbcore_leveldb_mcpe_SOURCE_DIR}/CMakeLists.txt")
    file(READ "${_ldb_cml}" _ldb_text)
    string(REPLACE "add_library(leveldb_mcpe SHARED)" "add_library(leveldb_mcpe STATIC)" _ldb_text "${_ldb_text}")
    if(NOT _ldb_text MATCHES "add_library\\(leveldb_mcpe STATIC\\)")
        message(FATAL_ERROR "Could not make leveldb-mcpe static: its CMakeLists.txt has changed.")
    endif()
    file(WRITE "${_ldb_cml}" "${_ldb_text}")
    add_subdirectory("${lbcore_leveldb_mcpe_SOURCE_DIR}" "${lbcore_leveldb_mcpe_BINARY_DIR}" EXCLUDE_FROM_ALL)
    if(TARGET leveldb_mcpe)
        set(LBCORE_LEVELDB_TARGET leveldb_mcpe)
    elseif(TARGET leveldb)
        set(LBCORE_LEVELDB_TARGET leveldb)
    else()
        message(FATAL_ERROR "The fetched leveldb-mcpe did not define a leveldb_mcpe or leveldb target.")
    endif()
    get_target_property(_ldb_type ${LBCORE_LEVELDB_TARGET} TYPE)
    if(_ldb_type STREQUAL "SHARED_LIBRARY")
        message(WARNING "The leveldb-mcpe fork built a SHARED library even though BUILD_SHARED_LIBS=OFF; "
                        "LBCore will not find it at run time. Build the fork statically yourself and pass -DLEVELDB_ROOT=...")
    endif()
    target_include_directories(LBCore PRIVATE ${lbcore_leveldb_mcpe_SOURCE_DIR}/include)
    include(CheckCXXSymbolExists)
    check_cxx_symbol_exists(fread_unlocked stdio.h LBCORE_HAVE_UNLOCKED_STDIO)
    if(NOT LBCORE_HAVE_UNLOCKED_STDIO)
        target_compile_definitions(${LBCORE_LEVELDB_TARGET} PRIVATE fread_unlocked=fread fwrite_unlocked=fwrite fflush_unlocked=fflush)
    endif()
endif()
# leveldb first, then zlib: static archives need their dependencies after them.
target_link_libraries(LBCore PRIVATE ${LBCORE_LEVELDB_TARGET} ZLIB::ZLIB)

# ---------------------------------------------------------------------------
# 8. Tests (ctest). tools/test_itemstack.cpp replays 29 ItemStackRequest packets
#    captured from a real client through the decoder; it needs none of the
#    network / OpenSSL / leveldb code.
# ---------------------------------------------------------------------------
if(LBCORE_BUILD_TESTS)
    enable_testing()
    add_executable(test_itemstack
        tools/test_itemstack.cpp
        LBBNet/Packets/ItemStackRequestPacket.cpp
        LBBNet/Packets/ItemStackIO.cpp
        LBBNet/Packets/DataTypeHelper.cpp
        LBBNet/Packets/CreativeItems.cpp
        LBBNet/Packets/CreativeItemData.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
        LBBNet/Server/ItemRules.cpp
        LBBNet/Server/ToolRules.cpp
        LBBNet/World/NbtTree.cpp
    )
    target_include_directories(test_itemstack PRIVATE tools)
    lbcore_enable_warnings(test_itemstack)
    lbcore_windows_settings(test_itemstack)
    add_test(NAME itemstack_requests COMMAND test_itemstack)
    # The 29th captured request drops an item this fresh state does not hold, so
    # "28 put an item" is the correct result and the program's own exit code only
    # reports decode failures. Check the summary line it prints.
    set_tests_properties(itemstack_requests PROPERTIES
        PASS_REGULAR_EXPRESSION "29 of 29 requests decoded, 28 put an item into the inventory")

    # Map import: old chunk formats and negative heights, on synthetic maps.
    add_executable(test_import
        tools/test_import.cpp
        LBBNet/World/ImportedWorld.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
    )
    target_link_libraries(test_import PRIVATE ZLIB::ZLIB)
    lbcore_enable_warnings(test_import)
    lbcore_windows_settings(test_import)
    add_test(NAME map_import COMMAND test_import)

    # Biomes: every on-disk biome format (1.18+ 3D, 2D, old terrain), damaged data, unknown ids, and the exact
    # network bytes sent with each chunk. Pass a map as the argument to check every chunk of that map.
    add_executable(test_biomes
        tools/test_biomes.cpp
        LBBNet/World/ImportedWorld.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
    )
    target_link_libraries(test_biomes PRIVATE ZLIB::ZLIB)
    lbcore_enable_warnings(test_biomes)
    lbcore_windows_settings(test_biomes)
    add_test(NAME biomes COMMAND test_biomes)
    set_tests_properties(biomes PROPERTIES PASS_REGULAR_EXPRESSION "biome tests passed")

    # Spawn point: level.dat spawn -> nearest safe spot, on synthetic worlds.
    add_executable(test_spawn
        tools/test_spawn.cpp
        LBBNet/World/SpawnPoint.cpp
        LBBNet/World/LevelDat.cpp
        LBBNet/World/NbtClassic.cpp
        LBBNet/World/ImportedWorld.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
    )
    target_link_libraries(test_spawn PRIVATE ZLIB::ZLIB)
    lbcore_enable_warnings(test_spawn)
    lbcore_windows_settings(test_spawn)
    add_test(NAME spawn_point COMMAND test_spawn)
    set_tests_properties(spawn_point PROPERTIES PASS_REGULAR_EXPRESSION "spawn tests passed")

    # Lobby protection rules: who is restricted, container/decoration blocks, abilities, config switch.
    add_executable(test_protection
        tools/test_protection.cpp
        LBBNet/Server/Protection.cpp
        Config/Config.cpp
    )
    lbcore_enable_warnings(test_protection)
    lbcore_windows_settings(test_protection)
    add_test(NAME lobby_protection COMMAND test_protection)
    set_tests_properties(lobby_protection PROPERTIES PASS_REGULAR_EXPRESSION "protection tests passed")

    # Working copy of the map, saved block data, reset. Pass a map to test copying it.
    add_executable(test_world_state
        tools/test_world_state.cpp
        LBBNet/World/WorldState.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
    )
    target_link_libraries(test_world_state PRIVATE ZLIB::ZLIB)
    lbcore_enable_warnings(test_world_state)
    lbcore_windows_settings(test_world_state)
    add_test(NAME world_state COMMAND test_world_state)

    # World blocks: dropped-item collision, falling blocks, break and place, on LBCore's own terrain plus edits. Run it
    # by hand with a map as the argument (test_world_blocks <map.mcworld|folder>) to run the same checks on that map.
    set(LBCORE_WORLD_TEST_SOURCES
        LBBNet/World/Openables.cpp
        LBBNet/World/BlockCollision.cpp
        LBBNet/World/WorldEdits.cpp
        LBBNet/World/WorldState.cpp
        LBBNet/World/EntitySave.cpp
        LBBNet/World/Gravity.cpp
        LBBNet/World/ItemEntities.cpp
        LBBNet/World/ImportedWorld.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockPlacement.cpp
        LBBNet/Packets/BlockDrops.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/BlockBreakEffects.cpp
        LBBNet/Packets/BlockSounds.cpp
        LBBNet/Packets/PlayerActionPacket.cpp
        LBBNet/Packets/ItemUse.cpp
        LBBNet/Packets/ChestView.cpp
        LBBNet/Packets/InventoryActions.cpp
        LBBNet/Packets/InventoryContentPacket.cpp
        LBBNet/Packets/Equipment.cpp
        LBBNet/Packets/PlayerInventory.cpp
        LBBNet/Packets/ItemStackIO.cpp
        LBBNet/Packets/UpdateBlockBroadcast.cpp
        LBBNet/Packets/DataTypeHelper.cpp
        LBBNet/Packets/CreativeItems.cpp
        LBBNet/Packets/CreativeItemData.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
        LBBNet/World/Liquids.cpp
        LBBNet/Packets/Bucket.cpp
        LBBNet/Server/Protection.cpp
        LBBNet/Server/ProtectionNotice.cpp
        LBBNet/Server/Survival.cpp
        LBBNet/Server/Smelting.cpp
        LBBNet/Server/Furnace.cpp
        LBBNet/Server/FurnaceUI.cpp
        LBBNet/Server/Potions.cpp
        LBBNet/Server/Brewing.cpp
        LBBNet/Server/BrewingUI.cpp
        LBBNet/Server/MapData.cpp
        LBBNet/Server/MapNet.cpp
        LBBNet/Server/Crafting.cpp
        LBBNet/Server/RecipeData.cpp
        LBBNet/Server/ItemRules.cpp
        LBBNet/Server/ToolRules.cpp
        LBBNet/Server/ToolUse.cpp
        LBBNet/Server/Effects.cpp
        LBBNet/World/Mobs.cpp
        LBBNet/Server/Workbench.cpp
        LBBNet/Server/Workstations.cpp
        LBBNet/Server/Experience.cpp
        LBBNet/World/ExperienceOrbs.cpp
        LBBNet/Server/ProjectileRules.cpp
        LBBNet/Server/RangedUse.cpp
        LBBNet/World/Projectiles.cpp
        LBBNet/Server/Tick.cpp
        LBBNet/Server/Weather.cpp
        LBBNet/Packets/LevelEventPacket.cpp
        LBBNet/Packets/SetTimePacket.cpp
        LBBNet/Packets/GameRulesChangedPacket.cpp
        LBBNet/Packets/UpdateAttributesPacket.cpp
        LBBNet/Packets/SetEntityDataPacket.cpp
    )
    add_executable(test_world_blocks tools/test_world_blocks.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_world_blocks PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_world_blocks)
    lbcore_windows_settings(test_world_blocks)
    add_test(NAME world_blocks COMMAND test_world_blocks)
    set_tests_properties(world_blocks PROPERTIES PASS_REGULAR_EXPRESSION "world block tests passed")

    # Anvil, grindstone, loom, enchanting table: item rules, workstation rules, and the screens with whole requests.
    add_executable(test_workstations tools/test_workstations.cpp Config/Config.cpp LBBNet/Packets/ItemStackRequestPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_workstations PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_workstations)
    lbcore_windows_settings(test_workstations)
    add_test(NAME workstations COMMAND test_workstations)
    set_tests_properties(workstations PROPERTIES PASS_REGULAR_EXPRESSION "workstation tests passed")

    # Cartography table and maps: recipes, storage, rendering, packets, using an empty map.
    add_executable(test_cartography tools/test_cartography.cpp Config/Config.cpp LBBNet/Packets/ItemStackRequestPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_cartography PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_cartography)
    lbcore_windows_settings(test_cartography)
    add_test(NAME cartography COMMAND test_cartography)
    set_tests_properties(cartography PROPERTIES PASS_REGULAR_EXPRESSION "cartography tests passed")

    # Nether: generated terrain, separate dimensions, lava speed, no water, arrival point, saving.
    add_executable(test_nether tools/test_nether.cpp LBBNet/World/DimensionArrival.cpp LBBNet/World/SpawnPoint.cpp LBBNet/World/LevelDat.cpp LBBNet/World/NbtClassic.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_nether PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_nether)
    lbcore_windows_settings(test_nether)
    add_test(NAME nether COMMAND test_nether)
    set_tests_properties(nether PROPERTIES PASS_REGULAR_EXPRESSION "nether tests passed")

    # End: generated island, void and arrival platform, separate dimensions, void limit, saving.
    add_executable(test_end tools/test_end.cpp LBBNet/World/DimensionArrival.cpp LBBNet/World/SpawnPoint.cpp LBBNet/World/LevelDat.cpp LBBNet/World/NbtClassic.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_end PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_end)
    lbcore_windows_settings(test_end)
    add_test(NAME end COMMAND test_end)
    set_tests_properties(end PROPERTIES PASS_REGULAR_EXPRESSION "end tests passed")

    # Survival: damage, armor, hunger, death, respawn state, saving of health. Pass nothing.
    add_executable(test_survival tools/test_survival.cpp Config/Config.cpp LBBNet/Server/PlayerData.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_survival PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_survival)
    lbcore_windows_settings(test_survival)
    add_test(NAME survival COMMAND test_survival)
    set_tests_properties(survival PROPERTIES PASS_REGULAR_EXPRESSION "survival tests passed")

    # Weather: the cycle, /weather and /gamerule, saving, what each client is sent, lightning.
    add_executable(test_weather tools/test_weather.cpp Config/Config.cpp LBBNet/Packets/SetTimePacket.cpp LBBNet/Packets/GameRulesChangedPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_weather PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_weather)
    lbcore_windows_settings(test_weather)
    add_test(NAME weather COMMAND test_weather)
    set_tests_properties(weather PROPERTIES PASS_REGULAR_EXPRESSION "weather tests passed")

    # Whitelist, bans, player limit, server message, console limits, their config keys.
    # Crafting: recipe table, matching, taking items, results, anti-duplication, whole requests.
    # Tick system: pacing, catch-up, freeze / step / rate, statistics, game time and the day, saving, tick-based item life.
    add_executable(test_tick tools/test_tick.cpp Config/Config.cpp LBBNet/Server/Tick.cpp LBBNet/Packets/SetTimePacket.cpp LBBNet/Packets/GameRulesChangedPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_tick PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_tick)
    lbcore_windows_settings(test_tick)
    add_test(NAME tick COMMAND test_tick)
    set_tests_properties(tick PROPERTIES PASS_REGULAR_EXPRESSION "tick tests passed")

    # Tools and melee: mining data, drops, durability, enchantments, combat, tilling / stripping / paths, saving.
    add_executable(test_tools tools/test_tools.cpp Config/Config.cpp LBBNet/Server/PlayerData.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_tools PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_tools)
    lbcore_windows_settings(test_tools)
    add_test(NAME tools COMMAND test_tools)
    set_tests_properties(tools PROPERTIES PASS_REGULAR_EXPRESSION "tool tests passed")

    # Status effects, potions, tipped arrows, enchantments and the enchanted books in the creative menu.
    add_executable(test_effects tools/test_effects.cpp Config/Config.cpp LBBNet/Server/PlayerData.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_effects PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_effects)
    lbcore_windows_settings(test_effects)
    add_test(NAME effects COMMAND test_effects)
    set_tests_properties(effects PROPERTIES PASS_REGULAR_EXPRESSION "effect tests passed")

    # Experience: level maths, sources, orbs, death, saving.
    add_executable(test_experience tools/test_experience.cpp Config/Config.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_experience PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_experience)
    lbcore_windows_settings(test_experience)
    add_test(NAME experience COMMAND test_experience)
    set_tests_properties(experience PROPERTIES PASS_REGULAR_EXPRESSION "experience tests passed")

    add_executable(test_projectiles tools/test_projectiles.cpp Config/Config.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_projectiles PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_projectiles)
    lbcore_windows_settings(test_projectiles)
    add_test(NAME projectiles COMMAND test_projectiles)
    set_tests_properties(projectiles PROPERTIES PASS_REGULAR_EXPRESSION "projectile tests passed")

    add_executable(test_crafting tools/test_crafting.cpp Config/Config.cpp LBBNet/Packets/ItemStackRequestPacket.cpp LBBNet/Packets/CraftingDataPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_crafting PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_crafting)
    lbcore_windows_settings(test_crafting)
    add_test(NAME crafting COMMAND test_crafting)
    set_tests_properties(crafting PROPERTIES PASS_REGULAR_EXPRESSION "crafting tests passed")

    add_executable(test_access tools/test_access.cpp LBBNet/Server/Access.cpp LBBNet/Server/Console.cpp Config/Config.cpp)
    lbcore_enable_warnings(test_access)
    lbcore_windows_settings(test_access)
    add_test(NAME access COMMAND test_access)
    set_tests_properties(access PROPERTIES PASS_REGULAR_EXPRESSION "access tests passed")

    # Console log switch: the file keeps every line, the console shows everything or only joins/leaves/chat/commands.
    add_executable(test_logger tools/test_logger.cpp Logging/Logger.cpp)
    lbcore_enable_warnings(test_logger)
    lbcore_windows_settings(test_logger)
    add_test(NAME logger COMMAND test_logger)
    set_tests_properties(logger PROPERTIES PASS_REGULAR_EXPRESSION "logger tests passed")

    # Furnaces: smelting and fuel data, the vanilla tick, saving, breaking, the screen's item rules.
    add_executable(test_furnace tools/test_furnace.cpp Config/Config.cpp LBBNet/Packets/ItemStackRequestPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_furnace PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_furnace)
    lbcore_windows_settings(test_furnace)
    add_test(NAME furnace COMMAND test_furnace)

    # Brewing stands: recipes, ticking, saving, breaking, the screen's item rules, the potion mixes in CraftingData.
    add_executable(test_brewing tools/test_brewing.cpp Config/Config.cpp LBBNet/Packets/ItemStackRequestPacket.cpp LBBNet/Packets/CraftingDataPacket.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_brewing PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_brewing)
    lbcore_windows_settings(test_brewing)
    add_test(NAME brewing COMMAND test_brewing)
    set_tests_properties(furnace PROPERTIES PASS_REGULAR_EXPRESSION "furnace tests passed")

    # Vanilla water and lava: flow, falling, drying up, infinite water, obsidian/cobblestone/stone, washing away,
    # waterlogging, buckets. Pass a map as the argument to also check that its liquids stay still.
    add_executable(test_liquids tools/test_liquids.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_liquids PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_liquids)
    lbcore_windows_settings(test_liquids)
    add_test(NAME liquids COMMAND test_liquids)
    set_tests_properties(liquids PROPERTIES PASS_REGULAR_EXPRESSION "liquid tests passed")

    # Armor stands, paintings and item frame contents of an imported map: both entity storage formats,
    # damaged data, and the exact packet bytes. Pass a map as the argument to try it on that map.
    add_executable(test_map_entities
        tools/test_map_entities.cpp
        LBBNet/World/MapEntities.cpp
        LBBNet/World/ImportedWorld.cpp
        LBBNet/World/BlockEntities.cpp
        LBBNet/World/MapReader.cpp
        LBBNet/World/NbtTree.cpp
        LBBNet/World/BlockUpgrade.cpp
        LBBNet/World/BlockSchemaData.cpp
        LBBNet/Packets/BlockHash.cpp
        LBBNet/Packets/ItemLookup.cpp
        LBBNet/Packets/ItemLookupData.cpp
        LBBNet/Packets/ItemStackIO.cpp
        LBBNet/Packets/DataTypeHelper.cpp
        LBBNet/Packets/CreativeItems.cpp
        LBBNet/Packets/CreativeItemData.cpp
    )
    target_include_directories(test_map_entities PRIVATE tools)
    target_link_libraries(test_map_entities PRIVATE ZLIB::ZLIB)
    lbcore_enable_warnings(test_map_entities)
    lbcore_windows_settings(test_map_entities)
    add_test(NAME map_entities COMMAND test_map_entities)
    set_tests_properties(map_entities PROPERTIES PASS_REGULAR_EXPRESSION "map entity tests passed")

    # Server mobs: list, limit, per-dimension and per-player visibility, update budget, footing, packet bytes.
    add_executable(test_mobs
        tools/test_mobs.cpp
        LBBNet/World/Mobs.cpp
        LBBNet/Packets/DataTypeHelper.cpp
    )
    lbcore_enable_warnings(test_mobs)
    lbcore_windows_settings(test_mobs)
    add_test(NAME mobs COMMAND test_mobs)
    set_tests_properties(mobs PROPERTIES PASS_REGULAR_EXPRESSION "mob tests passed")

    # Mob movement on the server's own blocks: gravity, steps, walls, ledges, water, lava, round robin.
    add_executable(test_mob_physics
        tools/test_mob_physics.cpp
        LBBNet/World/Mobs.cpp
        LBBNet/World/MobPhysics.cpp
        LBBNet/World/MobPath.cpp
        LBBNet/World/MobRules.cpp
        LBBNet/World/MobsWorld.cpp
        ${LBCORE_WORLD_TEST_SOURCES}
    )
    target_link_libraries(test_mob_physics PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_mob_physics)
    lbcore_windows_settings(test_mob_physics)
    add_test(NAME mob_physics COMMAND test_mob_physics)
    set_tests_properties(mob_physics PROPERTIES PASS_REGULAR_EXPRESSION "mob physics tests passed")

    # Mob paths, drops, natural spawning, visitor rule and the server's mob tick.
    add_executable(test_mob_ai
        tools/test_mob_ai.cpp
        LBBNet/World/Mobs.cpp
        LBBNet/World/MobPhysics.cpp
        LBBNet/World/MobPath.cpp
        LBBNet/World/MobRules.cpp
        LBBNet/World/MobsWorld.cpp
        LBBNet/World/MobsNet.cpp
        LBBNet/World/MobCombat.cpp
        LBBNet/World/MobExplosion.cpp
        LBBNet/World/MobSave.cpp
        ${LBCORE_WORLD_TEST_SOURCES}
    )
    target_link_libraries(test_mob_ai PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_mob_ai)
    lbcore_windows_settings(test_mob_ai)
    add_test(NAME mob_ai COMMAND test_mob_ai)
    set_tests_properties(mob_ai PROPERTIES PASS_REGULAR_EXPRESSION "mob ai tests passed")

    # Hostile mobs, explosions against lobby protection, mob saving and the map's own mobs.
    add_executable(test_mob_hostile
        tools/test_mob_hostile.cpp
        LBBNet/World/Mobs.cpp
        LBBNet/World/MobPhysics.cpp
        LBBNet/World/MobPath.cpp
        LBBNet/World/MobRules.cpp
        LBBNet/World/MobsWorld.cpp
        LBBNet/World/MobsNet.cpp
        LBBNet/World/MobCombat.cpp
        LBBNet/World/MobExplosion.cpp
        LBBNet/World/MobSave.cpp
        ${LBCORE_WORLD_TEST_SOURCES}
    )
    target_link_libraries(test_mob_hostile PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_mob_hostile)
    lbcore_windows_settings(test_mob_hostile)
    add_test(NAME mob_hostile COMMAND test_mob_hostile)
    set_tests_properties(mob_hostile PROPERTIES PASS_REGULAR_EXPRESSION "hostile mob tests passed")

    # Doors, trapdoors, gates, levers and buttons: clicks, protection, timers, collision, saving.
    add_executable(test_openables tools/test_openables.cpp Config/Config.cpp ${LBCORE_WORLD_TEST_SOURCES})
    target_link_libraries(test_openables PRIVATE ZLIB::ZLIB Threads::Threads)
    lbcore_enable_warnings(test_openables)
    lbcore_windows_settings(test_openables)
    add_test(NAME openables COMMAND test_openables)
    set_tests_properties(openables PROPERTIES PASS_REGULAR_EXPRESSION "openable tests passed")
endif()
