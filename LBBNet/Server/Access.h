#pragma once
// ---------------------------------------------------------------------------
// Who may join: whitelist, ban list and the player limit. No networking here.
//
//   whitelist.json        [ {"name":"Steve","xuid":"2535..."}, ... ]
//   banned-players.json   [ {"name":"Alex","xuid":"2535...","reason":"...","by":"Steve","date":"2026-12-19 14:03"}, ... ]
//
// Both live next to permissions.json, are rewritten atomically on every change and read again at startup.
// A damaged file is kept as <file>.bad (never overwritten) and the server starts with an empty list; the
// problem is logged. Hand edits are welcome: only "name" is needed, "xuid" is filled in when the player joins.
//
// Matching: by XUID when the entry has one, else by name (case-insensitive); a name-only entry gets the
// player's XUID the first time that player joins, so a later name change does not undo it.
//
// Login rules, in this order (checkLogin):
//   1. banned players are refused (also operators; /unban first);
//   2. with the whitelist on (white-list=true, or /whitelist on) players not on it are refused,
//      operators are always let in;
//   3. when max-players are online, further players are refused; operators are let in anyway so that
//      a full server can always be managed.
// ---------------------------------------------------------------------------
#include <string>
#include <vector>

namespace joinrules {

struct Verdict {
    bool allowed = true;
    std::string message;        // what the refused player reads
    bool serverFull = false;    // refused because of max-players (a different disconnect reason)
};

struct BanEntry {
    std::string name, xuid, reason, by, date;
};

enum class Result { Done, Already, NotFound, Invalid };

// Folder of the two files ("" = the working directory). Call load() afterwards.
void setDirectory(const std::string& dir);
void load();

Verdict checkLogin(const std::string& name, const std::string& xuid, bool isOperator, int otherPlayers);

bool whitelistActive();
void setWhitelistActive(bool on);        // /whitelist on|off: until the server restarts (server.properties decides at start)
Result whitelistAdd(const std::string& name, const std::string& xuid = std::string());
Result whitelistRemove(const std::string& nameOrXuid);
std::vector<std::string> whitelistNames();

// `by` is who did it (a player name or "console").
Result ban(const std::string& name, const std::string& xuid, const std::string& reason, const std::string& by);
Result unban(const std::string& nameOrXuid);
bool isBanned(const std::string& name, const std::string& xuid, BanEntry* out = nullptr);
std::vector<BanEntry> bans();

// Control characters removed (a tab becomes a space), trimmed, cut to maxLen bytes at a character boundary.
std::string cleanText(const std::string& text, size_t maxLen);
// Fills {player}, {online}, {max} and turns a literal "\n" into a line break.
std::string formatServerMessage(const std::string& templ, const std::string& player, int online, int max);

}  // namespace joinrules
