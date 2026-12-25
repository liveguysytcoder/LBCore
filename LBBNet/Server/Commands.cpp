#include "Effects.h"
#include "../World/MobSave.h"
#include "Tick.h"
#include "Weather.h"
#include "Commands.h"
#include "Experience.h"
#include "Access.h"
#include "AccessNet.h"
#include "Permissions.h"
#include "PlayerData.h"
#include "Survival.h"
#include "../World/WorldState.h"
#include "../World/BlockCollision.h"
#include "../World/Mobs.h"
#include "../World/MobPhysics.h"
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
#include "../../Logging/Logger.h"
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
string joinFrom(const vector<string>& a, size_t from);   // defined below

void cmdHelp(const CmdSender& s, CmdResult& r) {
    ok(r, "Available commands:");
    for (const CmdDef& d : commandCatalogue()) {
        if (d.opOnly && !s.console && !(s.player && s.player->isOperator)) continue;
        ok(r, string(s.console ? "" : "/") + d.name + " - " + d.description);
    }
    if (s.console) {       // only the terminal can run these (type them without a slash)
        ok(r, "debug [on|off] - Shows all debug lines (on) or only joins, leaves, chat and commands (off)");
        ok(r, "tell <player> <message> - Sends a private message (also: msg, w)");
        ok(r, "ops - Lists the operators");
        ok(r, "save - Saves all players now");
        ok(r, "stop - Saves everything and stops the server");
    }
}

// debug [on|off|toggle]: the console switch between every debug line and the quiet view. The log file is not affected.
void cmdDebug(const vector<string>& a, CmdResult& r) {
    if (a.size() > 2) { fail(r, "Usage: debug [on|off]"); return; }
    if (a.size() == 2) {
        const string v = lower(a[1]);
        if (v == "on" || v == "true" || v == "1" || v == "yes" || v == "all") setDebugLogs(true);
        else if (v == "off" || v == "false" || v == "0" || v == "no" || v == "quiet") setDebugLogs(false);
        else if (v == "toggle") setDebugLogs(!debugLogsEnabled());
        else if (v != "status") { fail(r, "Usage: debug [on|off]"); return; }
    }
    if (debugLogsEnabled())
        ok(r, "Debug logs are ON: every line is shown. Type \"debug off\" for the quiet view.");
    else
        ok(r, "Debug logs are OFF: only joins, leaves, chat and console commands are shown (lbcore.log.txt still has everything). Type \"debug on\" to see all.");
}

void cmdTell(const vector<string>& a, CmdResult& r) {
    if (a.size() < 3) { fail(r, "Usage: tell <player> <message>"); return; }
    const string text = joinrules::cleanText(joinFrom(a, 2), 300);
    if (text.empty()) { fail(r, "Usage: tell <player> <message>"); return; }
    for (ClientState* p : onlinePlayers()) {
        if (lower(p->displayName) != lower(a[1])) continue;
        sendPlainMessage(*p, "[Server -> you] " + text);
        ok(r, "Message sent to " + p->displayName);
        return;
    }
    fail(r, "Player not found online: " + a[1]);
}

void cmdOps(CmdResult& r) {
    const vector<string> names = perm::operatorNames();
    string joined;
    for (size_t i = 0; i < names.size(); i++) joined += (i ? ", " : "") + names[i];
    ok(r, to_string(names.size()) + " operator(s)" + (names.empty() ? string() : ": " + joined));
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

// /effect <player> <effect|clear> [seconds] [amplifier] [hideParticles]
void cmdEffect(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    const string usage = "Usage: /effect <player> <effect|clear> [seconds] [amplifier] [hideParticles]";
    if (a.size() < 3 || a.size() > 6) { fail(r, usage); return; }
    const bool clearing = lower(a[2]) == "clear";
    const int id = clearing ? 0 : effects::idByName(a[2]);
    if (!clearing && !id) { fail(r, "There is no effect named '" + a[2] + "'"); return; }
    long long seconds = 30, amplifier = 0;
    if (a.size() > 3 && (!parseInt(a[3], seconds) || seconds < 0 || seconds > 1000000)) { fail(r, usage); return; }
    if (a.size() > 4 && (!parseInt(a[4], amplifier) || amplifier < 0 || amplifier > 255)) { fail(r, usage); return; }
    const bool shown = !(a.size() > 5 && lower(a[5]) == "true");
    Targets t = resolveTargets(s, a[1]);
    if (!needTargets(r, t)) return;
    for (ClientState* p : t.players) {
        if (!p->spawned || p->vit.dead) { fail(r, p->displayName + " cannot take effects right now"); continue; }
        DimensionScope scope(p->dimension);
        if (clearing) { effects::clear(*p); ok(r, "Removed all effects from " + p->displayName); }
        else if (seconds == 0 && !effects::instant(id)) {
            effects::remove(*p, id);
            ok(r, "Removed " + string(effects::name(id)) + " from " + p->displayName);
        } else {
            effects::add(*p, id, int(amplifier), int(seconds * 20), shown);
            ok(r, "Gave " + string(effects::name(id)) + " to " + p->displayName);
        }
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

// /mob spawn [type] [player] | /mob remove [id|all] | /mob list
void cmdMob(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    const string usage = "Usage: /mob spawn [type] [player] | /mob remove [id|all] | /mob list | "
                         "/mob goto|follow [id|all] [player] | /mob stop [id|all]";
    const string action = a.size() > 1 ? lower(a[1]) : "";
    const string who = s.console ? "console" : s.player->displayName;

    if (action == "list" && a.size() == 2) {
        ok(r, "Mobs: " + to_string(mobs::all().size()) + " of " + to_string(getConfig().maxMobs));
        size_t shown = 0;
        for (const auto& [id, m] : mobs::all()) {
            if (shown++ == 20) { ok(r, "... and " + to_string(mobs::all().size() - 20) + " more"); break; }
            char pos[96];
            snprintf(pos, sizeof pos, "%.1f %.1f %.1f", m.x, m.y, m.z);
            const string label = m.name.empty() ? mobs::displayName(m.type) : mobs::displayName(m.type) + " \"" + m.name + "\"";
            ok(r, "#" + to_string(id) + " " + label + " at " + pos + " (" + dimensionName(m.dimension) + ")");
        }
        return;
    }

    if (action == "remove" && a.size() <= 3) {
        if (a.size() == 3 && lower(a[2]) == "all") {
            const size_t n = mobs::removeAll() + mobs::forgetUnknownMobs();
            mobs::saveMobs();
            cout << "[Mobs] " << who << " removed all mobs (" << n << ")\n";
            ok(r, "Removed " + to_string(n) + " mob(s)");
            return;
        }
        long long id = mobs::newestId();                    // no id: the newest one
        if (a.size() == 3 && !parseInt(a[2], id)) { fail(r, usage); return; }
        if (!mobs::remove(id)) { fail(r, a.size() == 3 ? "There is no mob #" + a[2] : string("There are no mobs")); return; }
        cout << "[Mobs] " << who << " removed mob #" << id << "\n";
        ok(r, "Removed mob #" + to_string(id));
        return;
    }

    // goto: walk to where the player stands now. follow: keep walking to the player. stop: forget both.
    if (((action == "goto" || action == "follow") && a.size() <= 4) || (action == "stop" && a.size() <= 3)) {
        const bool everyone = a.size() > 2 && lower(a[2]) == "all";
        long long id = mobs::newestId();
        if (a.size() > 2 && !everyone && !parseInt(a[2], id)) { fail(r, usage); return; }
        const ClientState* to = nullptr;
        if (action != "stop") {
            Targets t;
            if (a.size() == 4) t = resolveTargets(s, a[3]);
            else if (s.player) t.players.push_back(s.player);
            else { fail(r, "From the console you must name a player. " + usage); return; }
            if (!needTargets(r, t)) return;
            if (t.players.size() != 1 || !t.players.front()->spawned) { fail(r, "Name exactly one joined player"); return; }
            to = t.players.front();
            if (getConfig().mobPathSearchesPerTick <= 0) { fail(r, "Pathfinding is off (mob-path-searches-per-tick=0)"); return; }
        }
        vector<int64_t> ids;
        for (const auto& [mobId, m] : mobs::all())
            if ((everyone || mobId == id) && (!to || m.dimension == to->dimension)) ids.push_back(mobId);
        for (int64_t mobId : ids) {
            mobs::Mob& m = *mobs::find(mobId);
            m.path.clear();
            m.pathAt = 0;
            m.walkTicks = m.repathTicks = m.goalFails = 0;
            m.hasGoal = action == "goto";
            m.follow = action == "follow" ? to->entityId : 0;
            if (to) m.goal = {to->posX, to->posY - 1.62f, to->posZ};
        }
        if (ids.empty()) { fail(r, "No such mob in that player's dimension"); return; }
        ok(r, to_string(ids.size()) + " mob(s): " + action);
        return;
    }

    if (action != "spawn" || a.size() > 4) { fail(r, usage); return; }
    const string type = mobs::resolveType(a.size() > 2 ? a[2] : "pig");
    if (type.empty()) {
        cout << "[Mobs] " << who << " asked for an unsupported mob type '" << a[2] << "'\n";
        fail(r, "Unsupported mob type '" + a[2] + "'. Supported: " + mobs::typeList());
        return;
    }
    if (mobs::isHostile(type) && survival::difficulty() == 0) {
        fail(r, "The difficulty is peaceful. Set difficulty=easy|normal|hard in server.properties and restart");
        return;
    }
    Targets t;
    if (a.size() == 4) t = resolveTargets(s, a[3]);
    else if (s.player) t.players.push_back(s.player);
    else { fail(r, "From the console you must name a player: mob spawn pig <player>"); return; }
    if (!needTargets(r, t)) return;
    if (t.players.size() != 1) { fail(r, "Name exactly one player"); return; }
    const ClientState& p = *t.players.front();
    if (!p.spawned || !p.receivedAuthInput || p.dimensionPending || p.vit.dead) {
        fail(r, p.displayName + " is not ready (joining, changing dimension or dead); try again");
        return;
    }
    if (int(mobs::all().size()) >= getConfig().maxMobs) {
        fail(r, "The mob limit (max-mobs=" + to_string(getConfig().maxMobs) + ") is reached");
        return;
    }
    if (!isfinite(p.posX) || !isfinite(p.posY) || !isfinite(p.posZ) || !isfinite(p.yaw) ||
        fabs(p.posX) > 3e7f || fabs(p.posZ) > 3e7f) { fail(r, "That player's position is not usable"); return; }

    // Two blocks in front of the player, else one, else where the player is.
    DimensionScope scope(p.dimension);
    const float rad = p.yaw * 3.14159265f / 180.0f;
    const float feet = p.posY - 1.62f;
    for (float dist : {2.0f, 1.0f, 0.0f}) {
        const float x = floorf(p.posX - sinf(rad) * dist) + 0.5f, z = floorf(p.posZ + cosf(rad) * dist) + 0.5f;
        float y;
        if (!mobs::findFooting(int32_t(floorf(x)), feet, int32_t(floorf(z)), dimensionMinY(), dimensionMaxY(), collisionTopAt, y)) continue;
        if (!mobs::fits(mobs::realWorld(), type, x, y, z)) continue;       // e.g. a tall cow under a low ceiling
        const float face = fmodf(p.yaw + 180.0f, 360.0f);    // looking back at the player
        const int64_t id = mobs::spawn(type, p.dimension, x, y, z, face, getConfig().maxMobs);
        if (!id) break;
        char pos[96];
        snprintf(pos, sizeof pos, "%.1f %.1f %.1f", x, y, z);
        cout << "[Mobs] " << who << " spawned " << type << " #" << id << " at " << pos << " in the " << dimensionName(p.dimension) << "\n";
        ok(r, "Spawned " + mobs::displayName(type) + " #" + to_string(id) + " at " + pos);
        return;
    }
    fail(r, "There is no room or no floor for a mob here");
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

// /xp <amount> [player]  adds points; /xp <amount>L [player] adds levels (negative levels take them away).
void cmdXp(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() < 2 || a.size() > 3) { fail(r, "Usage: /xp <amount>[L] [player]  (5 = 5 points, 3L = 3 levels, -2L takes 2 levels)"); return; }
    string amount = a[1];
    bool levels = false;
    if (!amount.empty() && (amount.back() == 'L' || amount.back() == 'l')) { levels = true; amount.pop_back(); }
    char* end = nullptr;
    const long n = strtol(amount.c_str(), &end, 10);
    if (amount.empty() || *end != 0 || n > 1000000 || n < -1000000) { fail(r, "'" + a[1] + "' is not a whole number (add L for levels)"); return; }
    if (!levels && n < 0) { fail(r, "Points cannot be taken away; use levels, e.g. /xp -3L"); return; }
    Targets t;
    if (a.size() == 3) t = resolveTargets(s, a[2]);
    else if (s.player) t.players.push_back(s.player);
    else { fail(r, "From the console you must name a player. Usage: xp <amount>[L] <player>"); return; }
    if (!needTargets(r, t)) return;
    for (ClientState* p : t.players) {
        if (!p->spawned) { fail(r, p->displayName + " has not joined the world yet"); continue; }
        if (levels) experience::setLevels(*p, p->xpLevel + int(n));
        else experience::add(*p, int(n));
        ok(r, "Gave " + p->displayName + " " + to_string(n) + (levels ? " level(s)" : " point(s)") + " -- now level " + to_string(p->xpLevel));
    }
}

// /tick query | rate <ticks per second> | freeze | unfreeze | step [n]   (Java 1.20.3's /tick)
void cmdTick(const CmdSender& /*s*/, const vector<string>& a, CmdResult& r) {
    const string sub = a.size() > 1 ? a[1] : "query";
    if (sub == "query") { ok(r, ticking::describe()); return; }
    if (sub == "rate") {
        char* end = nullptr;
        const float v = a.size() > 2 ? strtof(a[2].c_str(), &end) : 0.0f;
        if (a.size() < 3 || *end != 0 || !ticking::setRate(v)) { fail(r, "Usage: /tick rate <1 - 10000>   (20 is normal speed)"); return; }
        ok(r, "Tick rate set to " + a[2] + " per second"); return;
    }
    if (sub == "freeze") { ticking::setFrozen(true); ok(r, "The game is frozen (/tick step to advance, /tick unfreeze to continue)"); return; }
    if (sub == "unfreeze") { ticking::setFrozen(false); ok(r, "The game runs again"); return; }
    if (sub == "step") {
        if (!ticking::frozen()) { fail(r, "Freeze the game first: /tick freeze"); return; }
        int n = 1;
        if (a.size() > 2) { char* end = nullptr; const long v = strtol(a[2].c_str(), &end, 10); if (*end != 0 || v < 1 || v > 100000) { fail(r, "Usage: /tick step [1 - 100000]"); return; } n = int(v); }
        ticking::requestSteps(n);
        ok(r, "Running " + to_string(n) + " tick(s)"); return;
    }
    fail(r, "Usage: /tick query | rate <n> | freeze | unfreeze | step [n]");
}

// /time set <day|noon|sunset|night|midnight|sunrise|ticks> | add <ticks> | query <daytime|gametime|day>
void cmdTime(const CmdSender& /*s*/, const vector<string>& a, CmdResult& r) {
    const string usage = "Usage: /time set <day|noon|sunset|night|midnight|sunrise|ticks> | add <ticks> | query <daytime|gametime|day>";
    if (a.size() < 3) { fail(r, usage); return; }
    const string sub = a[1], v = a[2];
    if (sub == "query") {
        if (v == "daytime") ok(r, "The time of day is " + to_string(ticking::dayTime()));
        else if (v == "gametime") ok(r, "The game time is " + to_string((unsigned long long)ticking::gameTick()));
        else if (v == "day") ok(r, "The day is " + to_string((long long)ticking::dayNumber()));
        else fail(r, usage);
        return;
    }
    if (sub == "set" || sub == "add") {
        int32_t named = 0;
        int64_t n = 0;
        if (sub == "set" && ticking::timeByName(v, named)) n = named;
        else {
            char* end = nullptr;
            const long long x = strtoll(v.c_str(), &end, 10);
            if (v.empty() || *end != 0 || x > 1000000000LL || x < -1000000000LL) { fail(r, usage); return; }
            n = x;
        }
        if (sub == "set") ticking::setDayTime(n); else ticking::addDayTime(n);
        ok(r, "The time of day is now " + to_string(ticking::dayTime()));
        return;
    }
    fail(r, usage);
}

// /weather and /gamerule live in Weather.cpp (so they can be tested without the rest of the command engine).
void cmdWeather(const vector<string>& a, CmdResult& r, bool gamerule) {
    for (const weather::Reply& m : gamerule ? weather::gameruleCommand(a) : weather::weatherCommand(a))
        if (m.ok) ok(r, m.text); else fail(r, m.text);
}

// ---- access: kick, ban, whitelist, say ----
string joinFrom(const vector<string>& a, size_t from) {
    string out;
    for (size_t i = from; i < a.size(); i++) out += (out.empty() ? "" : " ") + a[i];
    return joinrules::cleanText(out, 200);
}
string senderName(const CmdSender& s) { return s.console || !s.player ? "console" : s.player->displayName; }

// Operators can only be kicked or banned from the console, and nobody can do it to themselves.
bool mayPunish(const CmdSender& s, const string& name, bool online, bool isOp, CmdResult& r, const char* verb) {
    if (s.player && lower(s.player->displayName) == lower(name)) { fail(r, string("You cannot ") + verb + " yourself"); return false; }
    if (isOp && !s.console) { fail(r, string("Only the console can ") + verb + " an operator (" + name + ")"); return false; }
    (void)online;
    return true;
}

void cmdKick(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() < 2) { fail(r, "Usage: /kick <player> [reason]"); return; }
    Targets t = resolveTargets(s, a[1]);
    if (!needTargets(r, t)) return;
    const string reason = joinFrom(a, 2);
    for (ClientState* p : t.players) {
        if (!mayPunish(s, p->displayName, true, p->isOperator, r, "kick")) continue;
        kickClient(*p, "You were kicked from the server." + (reason.empty() ? string() : "\nReason: " + reason));
        ok(r, "Kicked " + p->displayName + (reason.empty() ? string() : ": " + reason));
    }
}

void cmdBan(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    if (a.size() < 2) { fail(r, "Usage: /ban <player> [reason]   (a name with spaces goes in \"quotes\")"); return; }
    if (a[1][0] == '@') { fail(r, "Name the player; selectors are not accepted here"); return; }
    ClientState* online = nullptr;
    for (ClientState* p : onlinePlayers()) if (lower(p->displayName) == lower(a[1])) online = p;
    const string name = online ? online->displayName : a[1];
    const string xuid = online ? online->xuid : string();
    const bool isOp = online ? online->isOperator : perm::levelForName(name, xuid) == perm::Operator;
    if (!mayPunish(s, name, online != nullptr, isOp, r, "ban")) return;
    const string reason = joinFrom(a, 2);
    switch (joinrules::ban(name, xuid, reason, senderName(s))) {
        case joinrules::Result::Done:
            ok(r, "Banned " + name + (reason.empty() ? string() : ": " + reason));
            if (online) kickClient(*online, "You are banned from this server." + (reason.empty() ? string() : "\nReason: " + reason));
            break;
        case joinrules::Result::Already: fail(r, name + " is already banned"); break;
        default: fail(r, "Could not ban '" + name + "' (invalid name, or the ban list cannot be saved)"); break;
    }
}

void cmdUnban(const vector<string>& a, CmdResult& r) {
    if (a.size() != 2) { fail(r, "Usage: /unban <player>"); return; }
    switch (joinrules::unban(a[1])) {
        case joinrules::Result::Done: ok(r, "Unbanned " + a[1]); break;
        case joinrules::Result::NotFound: fail(r, a[1] + " is not banned"); break;
        default: fail(r, "The ban list could not be saved"); break;
    }
}

void cmdBanList(CmdResult& r) {
    const auto list = joinrules::bans();
    if (list.empty()) { ok(r, "Nobody is banned"); return; }
    ok(r, "There are " + to_string(list.size()) + " banned players:");
    size_t shown = 0;
    for (const auto& b : list) {
        if (shown++ >= 40) { ok(r, "... and " + to_string(list.size() - 40) + " more (banned-players.json)"); break; }
        ok(r, b.name + (b.xuid.empty() ? string() : " [" + b.xuid + "]") + " by " + (b.by.empty() ? string("?") : b.by) +
              (b.date.empty() ? string() : " on " + b.date) + (b.reason.empty() ? string() : ": " + b.reason));
    }
}

void cmdWhitelist(const vector<string>& a, CmdResult& r) {
    const string usage = "Usage: /whitelist <add|remove|list|on|off|reload> [player]";
    if (a.size() < 2) { fail(r, usage); return; }
    const string action = lower(a[1]);
    if (action == "list") {
        const auto names = joinrules::whitelistNames();
        ok(r, string("The whitelist is ") + (joinrules::whitelistActive() ? "ON" : "off") + ", " + to_string(names.size()) + " players:");
        for (const string& n : names) ok(r, n);
    } else if (action == "on" || action == "off") {
        joinrules::setWhitelistActive(action == "on");
        ok(r, string("The whitelist is now ") + (action == "on" ? "ON" : "off") + " until the server restarts (white-list= in server.properties decides at start)");
    } else if (action == "reload") {
        joinrules::load();
        ok(r, "Reloaded whitelist.json and banned-players.json");
    } else if ((action == "add" || action == "remove") && a.size() >= 3) {
        const string name = a[2];
        if (name.empty() || name[0] == '@') { fail(r, "Name the player; selectors are not accepted here"); return; }
        if (action == "add") {
            ClientState* online = nullptr;
            for (ClientState* p : onlinePlayers()) if (lower(p->displayName) == lower(name)) online = p;
            switch (joinrules::whitelistAdd(online ? online->displayName : name, online ? online->xuid : string())) {
                case joinrules::Result::Done: ok(r, "Added " + name + " to the whitelist"); break;
                case joinrules::Result::Already: fail(r, name + " is already on the whitelist"); break;
                default: fail(r, "Could not add '" + name + "' (invalid name, or the whitelist cannot be saved)"); break;
            }
        } else {
            switch (joinrules::whitelistRemove(name)) {
                case joinrules::Result::Done: ok(r, "Removed " + name + " from the whitelist"); break;
                case joinrules::Result::NotFound: fail(r, name + " is not on the whitelist"); break;
                default: fail(r, "The whitelist could not be saved"); break;
            }
        }
    } else {
        fail(r, usage);
    }
}

void cmdSay(const CmdSender& s, const vector<string>& a, CmdResult& r) {
    const string text = joinrules::cleanText(joinFrom(a, 1), 300);
    if (text.empty()) { fail(r, "Usage: /say <message>"); return; }
    const string line = "[" + senderName(s) + "] " + text;
    for (ClientState* p : onlinePlayers()) sendPlainMessage(*p, line);
    ok(r, "Message sent to " + to_string(onlinePlayers().size()) + " players");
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
        {"mob",      "Spawns, removes or lists server mobs",     true,
            {{{"action", ParamType::Text, false}, {"value", ParamType::Text, true}, {"player", ParamType::Target, true}}}},
        {"kill",     "Kills a player",                           true,  {{{"player", ParamType::Target, true}}}},
        {"tick",     "Shows or changes the speed of the game clock", true, {{{"action", ParamType::Text, false}, {"value", ParamType::Text, true}}}},
        {"time",     "Changes or shows the time of day",          true,  {{{"action", ParamType::Text, false}, {"value", ParamType::Text, false}}}},
        {"weather",  "Changes or shows the weather",              true,  {{{"type", ParamType::Text, false}, {"duration", ParamType::Int, true}}}},
        {"gamerule", "Turns the day or weather cycle on or off",  true,  {{{"rule", ParamType::Text, false}, {"value", ParamType::Text, true}}}},
        {"xp",       "Gives experience points, or levels with an L", true, {{{"amount", ParamType::Text, false}, {"player", ParamType::Target, true}}}},
        {"kick",     "Disconnects a player",                     true,  {{{"player", ParamType::Target, false}, {"reason", ParamType::Text, true}}}},
        {"ban",      "Bans a player (banned-players.json)",      true,  {{{"player", ParamType::Text, false}, {"reason", ParamType::Text, true}}}},
        {"unban",    "Lifts a ban",                              true,  {{{"player", ParamType::Text, false}}}},
        {"banlist",  "Lists the banned players",                 true,  {{}}},
        {"whitelist","Manages the whitelist (add, remove, list, on, off, reload)", true,
            {{{"action", ParamType::Text, false}, {"player", ParamType::Text, true}}}},
        {"say",      "Sends a message to all players",           true,  {{{"message", ParamType::Text, false}}}},
        {"resetworld", "Resets the world to the original map",    true,  {{}}},
        {"effect",   "Adds or removes status effects",           true,
            {{{"player", ParamType::Target, false}, {"effect", ParamType::Text, false}, {"seconds", ParamType::Text, true},
              {"amplifier", ParamType::Int, true}, {"hideParticles", ParamType::Text, true}}}},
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
    if (sender.console && (name == "debug" || name == "logs")) { cmdDebug(a, r); return r; }
    if (sender.console && (name == "tell" || name == "msg" || name == "w")) { cmdTell(a, r); return r; }
    if (sender.console && name == "ops") { cmdOps(r); return r; }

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
    else if (name == "mob") cmdMob(sender, a, r);
    else if (name == "xp") cmdXp(sender, a, r);
    else if (name == "tick") cmdTick(sender, a, r);
    else if (name == "time") cmdTime(sender, a, r);
    else if (name == "weather") cmdWeather(a, r, false);
    else if (name == "gamerule") cmdWeather(a, r, true);
    else if (name == "kick") cmdKick(sender, a, r);
    else if (name == "ban") cmdBan(sender, a, r);
    else if (name == "unban" || name == "pardon") cmdUnban(a, r);
    else if (name == "banlist") cmdBanList(r);
    else if (name == "whitelist" || name == "allowlist") cmdWhitelist(a, r);
    else if (name == "say") cmdSay(sender, a, r);
    else if (name == "resetworld") cmdResetWorld(sender, a, r);
    else if (name == "give") cmdGive(sender, a, r);
    else if (name == "effect") cmdEffect(sender, a, r);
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
