#pragma once
// Dropped items and falling blocks, kept across restarts in <stateDir>/entities.nbt.
#include <string>

void loadEntities(const std::string& stateDir);   // after loadBlockEdits()
void saveEntities();
void tickEntitySave();                            // saves at once when something appears or goes, else every 5 s
