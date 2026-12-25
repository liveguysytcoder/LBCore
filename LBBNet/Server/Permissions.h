#pragma once
#include <string>
#include <vector>
#include "../../LBNet/Server/Clients.h"

// ---------------------------------------------------------------------------
// Player permission levels, stored in permissions.json next to the server
// executable (same idea as Bedrock Dedicated Server's permissions.json):
//
//     [ {"permission":"operator","xuid":"2535...","name":"Steve"}, ... ]
//
// Levels match the wire values of PermissionLevel (UpdateAbilities / AddPlayer):
//     0 visitor, 1 member, 2 operator.
//
//   member    normal player: /help /list /pos /version
//   operator  everything above plus /gamemode /give /op /deop
//   console   (this server's terminal) can do everything, incl. /stop
//
// A player is looked up by XUID first, then by name (case-insensitive). Names
// are only used until the player's XUID is known; it is then stored too.
// ---------------------------------------------------------------------------
namespace perm {

enum Level { Visitor = 0, Member = 1, Operator = 2 };

// Loads permissions.json and adds the `operators=` names from server.properties
// that are not in the file yet. Call once at startup.
void load();

// Level of this player according to the list (or the configured default).
Level levelFor(const ClientState& s);

// Level for a name / XUID without a ClientState (the player may be offline).
Level levelForName(const std::string& name, const std::string& xuid);

// Called at login: sets s.isOperator, binds a known XUID to a name-only entry.
void applyOnLogin(ClientState& s);

// Sets a level by name/XUID (the player may be offline). Saves the file.
// Returns false if nothing changed (already at that level).
bool setLevel(const std::string& name, const std::string& xuid, Level level);

// Names (or XUIDs, where no name is known) of everybody on the operator list.
std::vector<std::string> operatorNames();

// "visitor" / "member" / "operator"
const char* levelName(Level level);

// What UpdateAbilities / AddPlayer carry for this player.
inline uint8_t wirePermissionLevel(const ClientState& s) { return s.isOperator ? 2 : 1; }
// CommandPermissionLevel: 0 normal, 1 game directors (operators).
inline uint8_t wireCommandPermission(const ClientState& s) { return s.isOperator ? 1 : 0; }

}  // namespace perm
