#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// ---------------------------------------------------------------------------
// The server's command engine. Used for in-game commands (CommandRequest, see
// Chat.cpp) and for commands typed into the server console (see Server.cpp).
//
// Commands
//   member   /help /list /pos /version
//   operator /gamemode <mode> [target]      survival|creative|adventure|spectator|default
//            /give <target> <item> [amount] [data]
//            /op <target>      /deop <target>
//   console  everything above plus  stop  save
//
// Targets: a player name ("Steve" or "\"Name With Spaces\""), or a selector:
//   @s yourself   @a all players   @e all entities (players only, for now)
//   @p nearest player   @r a random player
// Selectors take optional arguments: [name=..] [c=..] [r=..] [rm=..] [m=..]
//   e.g.  @a[m=survival]   @p[r=10]   @r[c=2]
// ---------------------------------------------------------------------------

struct CmdMessage {
    string text;            // plain English line, or a translation key when `params` is used
    bool success;
    vector<string> params;
};

struct CmdResult {
    vector<CmdMessage> messages;
    uint32_t successCount = 0;
};

struct CmdSender {
    ClientState* player = nullptr;   // null for the server console
    bool console = false;
};

// ---- command catalogue (shared with AvailableCommands) ----
enum class ParamType { Int, Target, GameModeEnum, ItemEnum, Text };
struct CmdParam {
    const char* name;
    ParamType type;
    bool optional;
};
struct CmdDef {
    const char* name;
    const char* description;
    bool opOnly;                          // needs operator (permission "GameDirectors")
    vector<vector<CmdParam>> overloads;   // an empty overload = no arguments
};
const vector<CmdDef>& commandCatalogue();

// Runs one command line (a leading '/' is optional).
CmdResult runCommand(const CmdSender& sender, const string& line);

// Changes a player's game mode, tells them, and tells everyone else.
void setPlayerGameMode(ClientState& target, int32_t mode);

// Re-sends abilities + the command list after /op or /deop.
void refreshPlayerPermissions(ClientState& target);

// Runs a line typed into the server console and prints the result.
void runConsoleCommand(const string& line);
