#pragma once
// Armor stands and paintings of an imported vanilla map. Item frames are block entities and are
// handled in BlockEntities.cpp. Everything here is read-only: the map is parsed once at start-up
// into memory and shown to players from there; nothing is ever written back.
#include "BlockEntities.h"
#include "ImportedWorld.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct MapEntity {
    enum class Kind { ArmorStand, Painting };
    Kind kind = Kind::ArmorStand;
    int64_t id = 0;                    // unique and runtime id on the wire
    int32_t chunkX = 0, chunkZ = 0;    // chunk that lists the entity in the map
    int dimension = 0;                 // World/Dimension.h
    float x = 0, y = 0, z = 0;         // saved "Pos"; painting: centre of the painting
    float yaw = 0, pitch = 0;
    int direction = 0;                 // painting: 0 south, 1 west, 2 north, 3 east
    std::string motive;                // painting
    std::string customName;            // armor stand
    bool nameVisible = false;
    int pose = 0;                      // armor stand pose preset 0-12
    ChestItem mainhand, offhand, armor[4];   // armor: head, chest, legs, feet; count 0 = empty
};

struct MapEntityStats {
    size_t armorStands = 0, paintings = 0;
    size_t otherActors = 0;       // mobs, items, ... (not shown by this module)
    size_t skipped = 0;           // armor stands / paintings that could not be used (each one logged)
    size_t duplicates = 0;
    size_t missingRecords = 0;    // listed by a chunk but absent from the map
};

// Pure parsing, no globals. `log` receives one line per problem (already limited in number).
std::vector<MapEntity> parseMapEntities(const ImportedEntityRecords& records, MapEntityStats& stats,
                                        const std::function<void(const std::string&)>& log);

// Parses and keeps the entities for tickMapEntities(). Never throws; unknown data is logged.
void loadMapEntities(ImportedEntityRecords&& records);
const std::vector<MapEntity>& mapEntities();
const std::vector<size_t>* mapEntitiesInChunk(int32_t cx, int32_t cz, int dimension = 0);
void forgetMapEntityViewer(int64_t playerEntityId);   // after a dimension change

// Packets (each one starts with its packet id, ready for queueGamePacket).
std::vector<std::vector<uint8_t>> mapEntityAddPackets(const MapEntity& e);   // spawn + equipment
std::vector<uint8_t> mapEntityRemovePacket(const MapEntity& e);

// Shows and hides the entities per player, following the chunks each player has been sent.
void tickMapEntities();
