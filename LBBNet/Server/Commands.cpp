#include "Commands.h"
#include "Permissions.h"
#include "PlayerData.h"
#include "Survival.h"
#include "../World/WorldState.h"
#include "../Packets/DimensionChange.h"
#include "../Packets/AvailableCommandsPacket.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GameMode.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/SetPlayerGameTypePacket.h"
#include "../Packets/UpdateAbilitiesPacket.h"
#include "../Packets/UpdatePlayerGameTypePacket.h"
#include "../../Config/Config.h"
#include "Server.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>

using namespace std;

namespace {

string lower(string s) {
    transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

// ---- output helpers ----
void ok(CmdResult& r, const string& text) { r.messages.push_back({text, true, {}}); r.successCount++; }
void fail(CmdResult& r, const string& text) { r.messages.push_back({text, false, {}}); }

// A raw chat line shown only to `to` (used to notify players about changes made to them).
void sendPlainMessage(ClientState& to, const string& text) {
    vector<uint8_t> p;
    writeVarInt(p, 9);       // Text
    writeBool(p, false);     // needs translation
    writeUByte(p, 0);        // category: message only
    writeUByte(p, 0);        // type: raw
    writeString(p, text);
    writeString(p, "");      // xuid
    writeString(p, "");      // platform chat id
    writeBool(p, false);     // no filtered message
    queueGamePacket(to, p);
    flushGamePackets(serverSocket, to.addr, to);
}

// ---- tokenizer: spaces split, "quotes" and [selector args] stay in one token ----
vector<string> tokenize(const string& line) {
    vector<string> out;
    string cur;
    bool inQuote = false, have = false;
    int depth = 0;
    for (char c : line) {
        if (inQuote) {
            if (c == '"') { inQuote = false; }
            else { cur += c; }
        } else if (c == '"') {
            inQuote = true; have = true;
        } else if (c == '[') {
            depth++; cur += c; have = true;
        } else if (c == ']') {
            if (depth > 0) { depth--; }
            cur += c;
        } else if (c == ' ' && depth == 0) {
            if (have) { out.push_back(cur); cur.clear(); have = false; }
        } else {
            cur += c; have = true;
        }
    }
    if (have) out.push_back(cur);
    return out;
}

bool parseInt(const string& s, long long& v) {
    if (s.empty()) return false;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i >= s.size() || s.size() - i > 10) return false;
    for (size_t k = i; k < s.size(); k++) if (!isdigit((unsigned char)s[k])) return false;
    v = stoll(s);
    return true;
}

vector<ClientState*> onlinePlayers() {
    vector<ClientState*> v;
    forEachClient([&](ClientState& c) { if (c.spawned) v.push_back(&c); });
    sort(v.begin(), v.end(), [](ClientState* a, ClientState* b) { return lower(a->displayName) < lower(b->displayName); });
    return v;
}

float distSq(const ClientState& a, const ClientState& b) {
    float dx = a.posX - b.posX, dy = a.posY - b.posY, dz = a.posZ - b.posZ;
    return dx * dx + dy * dy + dz * dz;
}

// ---- target resolution ----
struct Targets {
    vector<ClientState*> players;
    bool isSelector = false;
    string error;          // set when the selector itself is malformed
};

Targets resolveTargets(const CmdSender& sender, const string& token) {
    Targets t;
    vector<ClientState*> all = onlinePlayers();

    if (token.empty() || token[0] != '@') {                       // a player name
        string n = lower(token);
        for (ClientState* c : all) if (lower(c->displayName) == n) t.players.push_back(c);
        return t;
    }

    t.isSelector = true;
    if (token.size() < 2) { t.error = "Invalid selector"; return t; }
    const char kind = (char)tolower((unsigned char)token[1]);
    if (string("aesprd").find(kind) == string::npos || kind == 'd') { t.error = "Unknown selector type '@" + string(1, kind) + "'"; return t; }

    // ---- arguments ----
    string argName; bool nameNeg = false;
    int limit = -1; double rMax = -1, rMin = -1; int mode = -100; bool onlyPlayers = true;
    size_t br = token.find('[');
    if (br != string::npos) {
        if (token.back() != ']') { t.error = "Selector arguments are not closed with ]"; return t; }
        string inner = token.substr(br + 1, token.size() - br - 2), part;
        for (size_t i = 0; i <= inner.size(); i++) {
            if (i < inner.size() && inner[i] != ',') { part += inner[i]; continue; }
            if (!part.empty()) {
                size_t eq = part.find('=');
                if (eq == string::npos) { t.error = "Selector argument '" + part + "' needs a value"; return t; }
                string k = lower(part.substr(0, eq)), v = part.substr(eq + 1);
                long long n = 0;
                if (k == "name") { nameNeg = !v.empty() && v[0] == '!'; argName = lower(nameNeg ? v.substr(1) : v); if (argName.size() > 1 && argName.front() == '"' && argName.back() == '"') argName = argName.substr(1, argName.size() - 2); }
                else if (k == "c" || k == "limit") { if (!parseInt(v, n) || n < 1) { t.error = "Bad value for c (must be 1 or more)"; return t; } limit = (int)n; }
                else if (k == "r") { if (!parseInt(v, n) || n < 0) { t.error = "Bad value for r"; return t; } rMax = (double)n; }
                else if (k == "rm") { if (!parseInt(v, n) || n < 0) { t.error = "Bad value for rm"; return t; } rMin = (double)n; }
                else if (k == "m" || k == "gamemode") { int32_t gmv; if (v == "default" || v == "d") gmv = gm::defaultMode(); else if (!gm::parse(v, gmv)) { t.error = "Unknown game mode '" + v + "'"; return t; } mode = gmv; }
                else if (k == "type") { onlyPlayers = (lower(v) == "player" || lower(v) == "minecraft:player"); }
                else { t.error = "Unsupported selector argument '" + k + "'"; return t; }
            }
            part.clear();
        }
    }
    if (!onlyPlayers) return t;                                   // no non-player entities exist

    // ---- base set ----
    vector<ClientState*> pool;
    if (kind == 's') { if (sender.player && sender.player->spawned) pool.push_back(sender.player); }
    else pool = all;

    // ---- filters ----
    vector<ClientState*> kept;
    for (ClientState* c : pool) {
        if (!argName.empty() && ((lower(c->displayName) == argName) == nameNeg)) continue;
        if (mode != -100 && c->gameMode != mode) continue;
        if ((rMax >= 0 || rMin >= 0) && sender.player) {
            double d = sqrt((double)distSq(*c, *sender.player));
            if (rMax >= 0 && d > rMax) continue;
            if (rMin >= 0 && d < rMin) continue;
        }
        kept.push_back(c);
    }

    // ---- ordering / limits ----
    if (kind == 'p' || kind == 'r') {
        if (kind == 'p' && sender.player) {
            // nearest first (the sender counts: /gamemode creative @p on yourself is normal in vanilla too)
            sort(kept.begin(), kept.end(), [&](ClientState* a, ClientState* b) { return distSq(*a, *sender.player) < distSq(*b, *sender.player); });
        } else if (kind == 'r') {
            static mt19937 rng{random_device{}()};
            shuffle(kept.begin(), kept.end(), rng);
        }
        const size_t n = limit > 0 ? (size_t)limit : 1;
        if (kept.size() > n) kept.resize(n);
    } else if (limit > 0 && kept.size() > (size_t)limit) {
        kept.resize((size_t)limit);
    }
    t.players = kept;
    return t;
}

// Resolves and reports "no target" problems. Returns false (and fills `r`) when there is nothing to act on.
bool needTargets(CmdResult& r, const Targets& t) {
    if (!t.error.empty()) { fail(r, t.error); return false; }
    if (t.players.empty()) { fail(r, "No targets matched selector"); return false; }
    return true;
}

// ---- the commands ----
void cmdHelp(const CmdSender& s, CmdResult& r) {
    ok(r, "Available commands:");
    for (const CmdDef& d : commandCatalogue()) {
        if (d.opOnly && !s.console && !(s.player && s.player->isOperator)) continue;
        ok(r, string("/") + d.name + " - " + d.description);
    }
}

void cmdList(CmdResult& r) {
    vector<ClientState*> p = onlinePlayers();
    string joined;
    for (size_t i = 0; i < p.size(); i++) joined += (i ? ", " : "") + p[i]->displayName;
    ok(r, "There are " + to_string(p.size()) + "/" + to_string(getConfig().maxPlayers) + " players online:");
    ok(r, joined);
}

void cmdPos(const CmdSender& s, CmdResult& r) {
    if (!s.player) { fail(r, "This command can only be used by a player"); return; }
    char buf[96];
    snprintf(buf, sizeof(buf), "Position: %.1f, %.1f, %.1f", s.player->posX, s.player->posY - 1.62f, s.player->posZ);
    ok(r, buf);
}

void cmdGamemode(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() < 2 || a.size() > 3) { fail(r, "Usage: /gamemode <survival|creative|adventure|spectator|default> [player]"); return; }
    int32_t mode;
    string m = lower(a[1]);
    if (m == "default" || m == "d") mode = gm::defaultMode();
    else if (!gm::parse(m, mode)) { fail(r, "Unknown game mode '" + a[1] + "'. Use survival, creative, adventure or spectator."); return; }

    Targets t;
    if (a.size() == 3) t = resolveTargets(s, a[2]);
    else if (s.player) t.players.push_back(s.player);
    else { fail(r, "From the console you must name a player: gamemode <mode> <player>"); return; }
    if (!needTargets(r, t)) return;

    for (ClientState* p : t.players) {
        setPlayerGameMode(*p, mode);
        if (p == s.player) ok(r, string("Set own game mode to ") + gm::displayName(mode) + " Mode");
        else {
            ok(r, "Set " + p->displayName + "'s game mode to " + gm::displayName(mode) + " Mode");
            sendPlainMessage(*p, "Your game mode has been updated to " + string(gm::displayName(mode)) + " Mode");
        }
    }
}

void cmdGive(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() < 3 || a.size() > 5) { fail(r, "Usage: /give <player> <item> [amount] [data]"); return; }
    long long amount = 1, data = 0;
    if (a.size() >= 4 && (!parseInt(a[3], amount) || amount < 1 || amount > 32767)) { fail(r, "The amount must be a number from 1 to 32767"); return; }
    if (a.size() == 5 && (!parseInt(a[4], data) || data < 0 || data > 32767)) { fail(r, "The data value must be a number from 0 to 32767"); return; }

    ResolvedItem item;
    if (!resolveItemName(a[2], (int)data, item)) { fail(r, "There is no item with the name '" + a[2] + "'"); return; }

    Targets t = resolveTargets(s, a[1]);
    if (!needTargets(r, t)) return;

    for (ClientState* p : t.players) {
        int given = addItemToInventory(*p, item, (int)amount);
        if (given > 0) {
            resyncInventory(*p);
            ok(r, "Gave " + to_string(given) + " * " + prettyItemName(item.name) + " to " + p->displayName);
        }
        if (given < amount)
            fail(r, p->displayName + "'s inventory is full: " + to_string((long long)amount - given) + " item(s) could not be given");
    }
}

void cmdDimension(const CmdSender& s, const vector<string>& a, int dimension, CmdResult& r) {
    const string usage = dimension == kNether ? "Usage: /nether [player]" : dimension == kEnd ? "Usage: /end [player]" : "Usage: /overworld [player]";
    if (a.size() > 2) { fail(r, usage); return; }
    Targets t;
    if (a.size() == 2) t = resolveTargets(s, a[1]);
    else if (s.player) t.players.push_back(s.player);
    else { fail(r, "From the console you must name a player. " + usage); return; }
    if (!needTargets(r, t)) return;
    for (ClientState* p : t.players) {
        if (switchDimension(*p, dimension)) ok(r, "Moved " + p->displayName + " to the " + dimensionName(dimension));
        else fail(r, p->displayName + " is already in the " + dimensionName(dimension));
    }
}

void cmdKill(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() > 2) { fail(r, "Usage: /kill [player]"); return; }
    Targets t;
    if (a.size() == 2) t = resolveTargets(s, a[1]);
    else if (s.player) t.players.push_back(s.player);
    else { fail(r, "From the console you must name a player. Usage: kill <player>"); return; }
    if (!needTargets(r, t)) return;
    for (ClientState* p : t.players) {
        if (!p->spawned) { fail(r, p->displayName + " has not joined the world yet"); continue; }
        if (p->vit.dead) { fail(r, p->displayName + " is already dead"); continue; }
        survival::kill(*p);
        ok(r, "Killed " + p->displayName);
    }
}

void cmdOp(const CmdSender& s, const vector<string>& a, bool makeOp, CmdResult& r) {
    const char* cmd = makeOp ? "op" : "deop";
    if (a.size() != 2) { fail(r, string("Usage: /") + cmd + " <player>"); return; }
    Targets t = resolveTargets(s, a[1]);
    if (!t.error.empty()) { fail(r, t.error); return; }
    const perm::Level level = makeOp ? perm::Operator : perm::Member;

    if (t.players.empty()) {
        // Not online: allow plain names (not selectors) so an operator can be prepared in advance.
        if (t.isSelector || a[1].empty()) { fail(r, "No targets matched selector"); return; }
        if (perm::setLevel(a[1], "", level)) ok(r, string(makeOp ? "Opped: " : "De-opped: ") + a[1] + " (offline; applies when they join)");
        else fail(r, "Nothing changed. " + a[1] + (makeOp ? " is already an operator" : " is not an operator"));
        return;
    }
    for (ClientState* p : t.players) {
        if (!perm::setLevel(p->displayName, p->xuid, level) && p->isOperator == makeOp) {
            fail(r, "Nothing changed. " + p->displayName + (makeOp ? " is already an operator" : " is not an operator"));
            continue;
        }
        p->isOperator = makeOp;
        refreshPlayerPermissions(*p);
        sendPlainMessage(*p, makeOp ? "You are now an operator" : "You are no longer an operator");
        ok(r, string(makeOp ? "Opped: " : "De-opped: ") + p->displayName);
    }
}

// Destructive, so it has to be given twice by the same sender within 30 seconds.
void cmdResetWorld(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    static string asker;
    static chrono::steady_clock::time_point asked;
    if (a.size() != 1) { fail(r, "Usage: /resetworld (then /resetworld again to confirm)"); return; }
    const string who = s.console ? "#console" : lower(s.player->displayName);
    const auto now = chrono::steady_clock::now();
    if (asker != who || now - asked > chrono::seconds(30)) {
        asker = who;
        asked = now;
        ok(r, "This discards all block changes and dropped items, and STOPS the server. "
              "Run /resetworld again within 30 seconds to confirm.");
        return;
    }
    asker.clear();
    if (!scheduleWorldReset()) { fail(r, "The reset could not be recorded; nothing was changed"); return; }
    cout << "[Command] world reset requested by " << who << "\n";
    ok(r, "World reset scheduled. The server is stopping; start it again to finish.");
    for (ClientState* p : onlinePlayers())
        if (p != s.player) sendPlainMessage(*p, "The server is stopping to reset the world");
    stopServer();
}

}  // namespace

// ===========================================================================
const vector<CmdDef>& commandCatalogue() {
    static const vector<CmdDef> defs = {
        {"help",     "Lists the available commands",             false, {{}}},
        {"list",     "Lists the players currently online",       false, {{}}},
        {"pos",      "Shows your current coordinates",           false, {{}}},
        {"version",  "Shows the server version",                 false, {{}}},
        {"gamemode", "Sets a player's game mode",                true,
            {{{"mode", ParamType::GameModeEnum, false}, {"player", ParamType::Target, true}}}},
        {"nether",   "Moves a player to the Nether",             true,  {{{"player", ParamType::Target, true}}}},
        {"end",      "Moves a player to the End",                true,  {{{"player", ParamType::Target, true}}}},
        {"overworld","Moves a player back to the Overworld",     true,  {{{"player", ParamType::Target, true}}}},
        {"kill",     "Kills a player",                           true,  {{{"player", ParamType::Target, true}}}},
        {"resetworld", "Resets the world to the original map",    true,  {{}}},
        {"give",     "Gives an item to a player",                true,
            {{{"player", ParamType::Target, false}, {"itemName", ParamType::ItemEnum, false},
              {"amount", ParamType::Int, true}, {"data", ParamType::Int, true}}}},
        {"op",       "Makes a player a server operator",         true,  {{{"player", ParamType::Target, false}}}},
        {"deop",     "Removes a player's operator status",       true,  {{{"player", ParamType::Target, false}}}},
    };
    return defs;
}

void setPlayerGameMode(ClientState& t, int32_t mode) {
    t.gameMode = mode;
    t.isBreakingBlock = false;
    sendSetPlayerGameType(serverSocket, t.addr, t, mode);
    sendUpdateAbilities(serverSocket, t.addr, t);
    flushGamePackets(serverSocket, t.addr, t);
    if (t.entityId != 0) {
        forEachClient([&](ClientState& o) {
            if (&o == &t || !o.spawned) return;
            sendUpdatePlayerGameType(serverSocket, o.addr, o, mode, t.entityId, t.lastAuthInputTick);
            flushGamePackets(serverSocket, o.addr, o);
        });
    }
    cout << "[Command] " << t.displayName << " is now in " << gm::name(mode) << " mode\n";
}

void refreshPlayerPermissions(ClientState& t) {
    sendUpdateAbilities(serverSocket, t.addr, t);
    sendAvailableCommands(serverSocket, t.addr, t);
    flushGamePackets(serverSocket, t.addr, t);
    cout << "[Permissions] " << t.displayName << " is now "
         << (t.isOperator ? "an operator" : "a member") << "\n";
}

CmdResult runCommand(const CmdSender& sender, const string& line) {
    CmdResult r;
    vector<string> a = tokenize(line);
    if (!a.empty() && !a[0].empty() && a[0][0] == '/') a[0].erase(0, 1);
    if (a.empty() || a[0].empty()) { fail(r, "Type /help for a list of commands"); return r; }
    const string name = lower(a[0]);

    // Console-only commands.
    if (sender.console && name == "stop") { ok(r, "Stopping the server"); stopServer(); return r; }
    if (sender.console && name == "sound") {          // sound <name> [volume] [pitch] -- audio test, e.g. "sound dig.wood"
        if (a.size() < 2) { fail(r, "Usage: sound <name> [volume] [pitch]   e.g. sound dig.wood"); return r; }
        const float vol = a.size() > 2 ? (float)atof(a[2].c_str()) : 1.0f, pit = a.size() > 3 ? (float)atof(a[3].c_str()) : 1.0f;
        playNamedSoundToAll(a[1], vol, pit); ok(r, "Played " + a[1]); return r;
    }
    if (sender.console && name == "save") { saveAllPlayers(); ok(r, "Saved all players"); return r; }

    // Known and allowed? Otherwise behave like vanilla: the same "unknown command" reply.
    const CmdDef* def = nullptr;
    for (const CmdDef& d : commandCatalogue()) if (name == d.name) { def = &d; break; }
    if (!def || (def->opOnly && !sender.console && !(sender.player && sender.player->isOperator))) {
        r.messages.push_back({"commands.generic.unknown", false, {name}});
        return r;
    }

    if (name == "help") cmdHelp(sender, r);
    else if (name == "list") cmdList(r);
    else if (name == "pos") cmdPos(sender, r);
    else if (name == "version")
        ok(r, "LBCore for Minecraft Bedrock " + getConfig().versionName + " (protocol " + to_string(getConfig().protocolVersion) + ")");
    else if (name == "gamemode") cmdGamemode(sender, a, r);
    else if (name == "nether") cmdDimension(sender, a, kNether, r);
    else if (name == "end") cmdDimension(sender, a, kEnd, r);
    else if (name == "overworld") cmdDimension(sender, a, kOverworld, r);
    else if (name == "kill") cmdKill(sender, a, r);
    else if (name == "resetworld") cmdResetWorld(sender, a, r);
    else if (name == "give") cmdGive(sender, a, r);
    else if (name == "op") cmdOp(sender, a, true, r);
    else if (name == "deop") cmdOp(sender, a, false, r);
    return r;
}

void runConsoleCommand(const string& line) {
    CmdSender s;
    s.console = true;
    CmdResult r = runCommand(s, line);
    for (const CmdMessage& m : r.messages) {
        if (m.text == "commands.generic.unknown")
            cout << "[Console] Unknown command: " << (m.params.empty() ? "" : m.params[0]) << " (type help)\n";
        else
            cout << "[Console] " << m.text << "\n";
    }
}
