#pragma once
#include "../../LBNet/Server/Clients.h"

// ---------------------------------------------------------------------------
// Persistent per-player data: worlds/<level>/players/<xuid>.dat
//
// Saved: game mode, hotbar selection, position + rotation, and every item in the
// 36-slot inventory, offhand and the 4 armor slots (name, count, aux, block
// state and item NBT). NOT tracked by this server yet (so not saved): health,
// hunger, experience, status effects.
//
// File name: the player's XUID; players without one (offline/test logins) fall
// back to their identity UUID, then their name.
//
// Safety rules:
//   * Nothing is written for a player until their data was loaded AND the spawn
//     sequence completed, so a failed join can never wipe a good save.
//   * Files are written to *.tmp and renamed, so a crash cannot leave half a file.
//   * A corrupt file is renamed to *.bad (never deleted) and the player starts fresh.
//   * Items that no longer exist in the game's item registry are dropped on load.
// ---------------------------------------------------------------------------

// Creates the players/ folder. Call once at startup after the world folder exists.
void initPlayerData(const std::string& worldPath);

// Login: restores this player from disk (or gives them defaults) and fills
// gameMode, the inventory arrays, hasSavedPosition/saved* and playerDataLoaded.
void loadPlayerData(ClientState& s);

// Writes one player (no-op unless playerDataLoaded && spawned).
void savePlayerData(const ClientState& s);

// Writes every online player.
void saveAllPlayers();
