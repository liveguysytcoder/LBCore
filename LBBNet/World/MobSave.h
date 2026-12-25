#pragma once
// Mobs on disk: <world>/mobs.nbt for the Overworld and dimension_<n>/mobs.nbt for the others. The first time a map is
// served, its own mobs of supported types are read from the map (which is never written).
#include "ImportedWorld.h"
#include "Mobs.h"
#include "NbtTree.h"
#include <string>
#include <vector>

namespace mobs {

struct MapMob { Mob mob; Tag source; };
// Pure parsing of both entity formats (1.18.30+ actor records and the older per-chunk lists).
std::vector<MapMob> parseMapMobs(const ImportedEntityRecords& records);

// Call once at start-up. Uses the saved files; `fromMap` is added when this world has never taken the map's mobs.
// importMap=false leaves them for a later start.
void loadMobs(const std::string& stateDir, std::vector<MapMob> fromMap, bool importMap);
void saveMobs();
void tickMobSave();         // saves at once when a mob appears, dies or goes, else every 5 s if something changed
// Saved entries this version cannot read are written back unchanged until this is called (/mob remove all).
size_t forgetUnknownMobs();
void forgetMobSaveData();   // tests only

}  // namespace mobs
