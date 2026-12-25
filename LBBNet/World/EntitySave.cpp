#include "ExperienceOrbs.h"
#include "EntitySave.h"
#include "Gravity.h"
#include "ItemEntities.h"
#include "Projectiles.h"
#include "WorldState.h"
#include <chrono>
#include <iostream>

using namespace std;

namespace {
string g_path;
uint64_t g_savedRevision = 0;
bool g_savedEmpty = true;
chrono::steady_clock::time_point g_lastSave;
uint64_t revision() { return droppedItemsRevision() + fallingBlocksRevision() + orbs::revision() + projectiles::revision(); }
}

void loadEntities(const string& stateDir) {
    g_path = stateDir + "/entities.nbt";
    g_savedEmpty = true;
    Tag root;
    if (readNbtFile(g_path, root)) {
        if (const Tag* t = root.get("Items")) loadDroppedItems(*t);
        if (const Tag* t = root.get("Falling")) loadFallingBlocks(*t);
        if (const Tag* t = root.get("Orbs")) orbs::load(*t);
        if (const Tag* t = root.get("Projectiles")) projectiles::load(*t);
        g_savedEmpty = false;
    }
    g_savedRevision = revision();
}

void saveEntities() {
    if (g_path.empty()) return;
    Tag root;
    root.type = 10;
    root.fields["Items"] = saveDroppedItems();
    root.fields["Falling"] = saveFallingBlocks();
    root.fields["Orbs"] = orbs::save();
    root.fields["Projectiles"] = projectiles::save();
    const bool empty = root.fields["Items"].list.empty() && root.fields["Falling"].list.empty() && root.fields["Orbs"].list.empty() &&
                       root.fields["Projectiles"].list.empty();
    g_lastSave = chrono::steady_clock::now();
    g_savedRevision = revision();
    if (empty && g_savedEmpty) return;
    if (writeNbtFile(g_path, root)) g_savedEmpty = empty;
    else cout << "[World] WARNING: could not save " << g_path << "\n";
}

void tickEntitySave() {
    if (revision() != g_savedRevision || chrono::steady_clock::now() - g_lastSave >= chrono::seconds(5)) saveEntities();
}
