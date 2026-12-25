#pragma once
// Arrows, thrown tridents, snowballs, eggs, ender pearls and experience bottles: flight, hits, sticking in blocks,
// pickup, Loyalty, and saving with the other entities (EntitySave.cpp). They never change blocks. docs/PROJECTILES.md.
#include <cstddef>
#include <cstdint>
#include <string>
#include "NbtTree.h"
#include "../Server/ProjectileRules.h"
#include "../../LBNet/Server/Clients.h"

namespace projectiles {

struct Launch {                      // everything needed to start one projectile
    projrules::Kind kind = projrules::Kind::Arrow;
    int   dimension = 0;
    float x = 0, y = 0, z = 0;       // start position
    float vx = 0, vy = 0, vz = 0;    // blocks per tick
    int64_t ownerEntityId = 0;       // ClientState::entityId of the shooter, 0 = nobody (loaded from disk)
    std::string ownerName;           // for death messages
    float baseDamage = 2.0f;         // arrows: 2.0 + power bonus; trident: 8.0
    bool  crit = false;
    int   punch = 0, flame = 0, pierce = 0, loyalty = 0;
    int   pickup = 1;                // 0 not pickable, 1 survival players, 2 creative players only
    ClientState::ItemStackSlot item; // what a pickup gives back
    bool  ownerCreative = false;
    std::string mobType;             // set when a mob shot it: hits players whatever pvp= says
};
void launch(const Launch& l);        // adds it and shows it to players who see that spot
void tick();                         // ONE game tick; called from runOneGameTick()
bool moving();                       // anything in flight
size_t count();
uint64_t revision();
void forgetViewer(int64_t playerEntityId);
Tag save();
void load(const Tag& list);
void forgetAll();                    // tests only: empties the module without telling anyone

}  // namespace projectiles
