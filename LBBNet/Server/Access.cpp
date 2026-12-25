#include "Access.h"
#include "FileUtil.h"
#include "../../Config/Config.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>

using namespace std;

namespace joinrules {

namespace {

struct Entry { string name, xuid, reason, by, date; };

string g_dir;
vector<Entry> g_whitelist, g_bans;
bool g_whitelistOn = false;
bool g_whitelistOverride = false;          // /whitelist on|off was used

string path(const char* file) { return g_dir.empty() ? string(file) : g_dir + "/" + file; }
const char* kWhitelistFile = "whitelist.json";
const char* kBanFile = "banned-players.json";

string lower(string s) {
    transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

bool allDigits(const string& s) {
    return !s.empty() && all_of(s.begin(), s.end(), [](unsigned char c) { return isdigit(c); });
}

string trim(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == string::npos ? string() : s.substr(a, b - a + 1);
}

// ------------------------------------------------------------------ a small, strict reader for these two files
// Parses  [ {"key":"value", ...}, ... ]  (string values only; other values are skipped). Quotes, braces
// and escapes inside strings are handled, so a ban reason can contain anything.
struct Reader {
    const string& t;
    size_t i = 0;
    explicit Reader(const string& text) : t(text) {}
    void ws() { while (i < t.size() && isspace((unsigned char)t[i])) i++; }
    bool eat(char c) { ws(); if (i < t.size() && t[i] == c) { i++; return true; } return false; }

    static void utf8(string& o, unsigned cp) {
        if (cp < 0x80) o += char(cp);
        else if (cp < 0x800) { o += char(0xC0 | cp >> 6); o += char(0x80 | (cp & 0x3F)); }
        else { o += char(0xE0 | cp >> 12); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
    }

    bool str(string& out) {
        ws();
        if (i >= t.size() || t[i] != '"') return false;
        i++;
        out.clear();
        while (i < t.size()) {
            char c = t[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= t.size()) return false;
            char e = t[i++];
            switch (e) {
                case 'n': out += ' '; break;
                case 't': out += ' '; break;
                case 'r': break;
                case 'b': case 'f': break;
                case 'u': {
                    if (i + 4 > t.size()) return false;
                    unsigned cp = 0;
                    for (int k = 0; k < 4; k++) {
                        char h = t[i++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= unsigned(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= unsigned(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= unsigned(h - 'A' + 10);
                        else return false;
                    }
                    if (cp >= 0x20) utf8(out, cp);
                    break;
                }
                default: out += e; break;      // \" \\ \/
            }
        }
        return false;                          // string never closed
    }

    // Skips a value that is not a string (number, true/false/null, or a nested structure).
    bool skipValue() {
        ws();
        if (i >= t.size()) return false;
        if (t[i] == '"') { string s; return str(s); }
        if (t[i] == '{' || t[i] == '[') {
            const char open = t[i], close = open == '{' ? '}' : ']';
            int depth = 0;
            while (i < t.size()) {
                if (t[i] == '"') { string s; if (!str(s)) return false; continue; }
                if (t[i] == open) depth++;
                else if (t[i] == close && --depth == 0) { i++; return true; }
                i++;
            }
            return false;
        }
        while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != ']') i++;
        return true;
    }

    bool object(map<string, string>& out) {
        if (!eat('{')) return false;
        if (eat('}')) return true;
        for (;;) {
            string key, value;
            if (!str(key) || !eat(':')) return false;
            ws();
            if (i < t.size() && t[i] == '"') { if (!str(value)) return false; out[key] = value; }
            else if (!skipValue()) return false;
            if (eat(',')) continue;
            return eat('}');
        }
    }

    bool list(vector<map<string, string>>& out) {
        if (!eat('[')) return false;
        if (eat(']')) return true;
        for (;;) {
            map<string, string> o;
            if (!object(o)) return false;
            out.push_back(std::move(o));
            if (eat(',')) continue;
            if (!eat(']')) return false;
            ws();
            return i >= t.size();                // nothing but whitespace after the list
        }
    }
};

string escape(const string& s) {
    string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

bool readFile(const string& p, string& out) {
    ifstream f(p, ios::binary);
    if (!f) return false;
    out.assign(istreambuf_iterator<char>(f), istreambuf_iterator<char>());
    return true;
}

void loadList(const char* file, vector<Entry>& into, bool isBan) {
    into.clear();
    string text;
    const string p = path(file);
    if (!readFile(p, text)) return;                        // no file yet: an empty list
    Reader r(text);
    vector<map<string, string>> rows;
    r.ws();
    const bool blank = r.i >= text.size();
    if (blank) return;
    if (!r.list(rows)) {
        cout << "[Access] ERROR: " << p << " is not valid JSON; kept as " << p << ".bad and starting with an empty list. "
             << "Fix or remove the file.\n";
        replaceFile(p, p + ".bad");
        return;
    }
    for (auto& row : rows) {
        Entry e;
        e.name = trim(row["name"]);
        e.xuid = trim(row["xuid"]);
        e.reason = row["reason"]; e.by = row["by"]; e.date = row["date"];
        if (e.name.empty() && e.xuid.empty()) { cout << "[Access] an entry without name or xuid in " << p << " was skipped\n"; continue; }
        if (!e.xuid.empty() && !allDigits(e.xuid)) { cout << "[Access] entry \"" << e.name << "\" has a bad xuid and was skipped\n"; continue; }
        into.push_back(e);
    }
    (void)isBan;
}

bool saveList(const char* file, const vector<Entry>& list, bool isBan) {
    const string p = path(file), tmp = p + ".tmp";
    {
        ofstream f(tmp, ios::binary | ios::trunc);
        if (!f) { cout << "[Access] WARNING: cannot write " << p << "\n"; return false; }
        f << "[\n";
        for (size_t i = 0; i < list.size(); i++) {
            const Entry& e = list[i];
            f << "  {\"name\":\"" << escape(e.name) << "\",\"xuid\":\"" << escape(e.xuid) << "\"";
            if (isBan) f << ",\"reason\":\"" << escape(e.reason) << "\",\"by\":\"" << escape(e.by) << "\",\"date\":\"" << escape(e.date) << "\"";
            f << "}" << (i + 1 < list.size() ? "," : "") << "\n";
        }
        f << "]\n";
        f.flush();
        if (!f) { cout << "[Access] WARNING: cannot write " << p << "\n"; removeFile(tmp); return false; }
    }
    if (!replaceFile(tmp, p)) { cout << "[Access] WARNING: could not replace " << p << "\n"; removeFile(tmp); return false; }
    return true;
}

// Index of the entry for this player, or -1. `name` / `xuid` may be empty (one of them is enough).
int find(const vector<Entry>& list, const string& name, const string& xuid) {
    if (!xuid.empty())
        for (size_t i = 0; i < list.size(); i++) if (list[i].xuid == xuid) return int(i);
    const string n = lower(name);
    if (n.empty()) return -1;
    for (size_t i = 0; i < list.size(); i++) {
        if (lower(list[i].name) != n) continue;
        // An entry bound to another account is not this player, unless this login carries no XUID to compare.
        if (!xuid.empty() && !list[i].xuid.empty()) continue;
        return int(i);
    }
    return -1;
}

// A login matched an entry: remember the XUID / current name, so renames cannot undo it.
void refresh(vector<Entry>& list, int idx, const char* file, bool isBan, const string& name, const string& xuid) {
    Entry& e = list[size_t(idx)];
    bool dirty = false;
    if (e.xuid.empty() && !xuid.empty()) { e.xuid = xuid; dirty = true; }
    if (!name.empty() && e.name != name && (e.xuid == xuid || e.name.empty())) { e.name = name; dirty = true; }
    if (dirty) saveList(file, list, isBan);
}

string now() {
    time_t t = time(nullptr);
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%d %H:%M", localtime(&t));
    return b;
}

bool validName(const string& n) { return !n.empty() && n.size() <= 64; }

}  // namespace

// ============================================================ public
void setDirectory(const string& dir) { g_dir = dir; }

void load() {
    loadList(kWhitelistFile, g_whitelist, false);
    loadList(kBanFile, g_bans, true);
    if (!g_whitelistOverride) g_whitelistOn = getConfig().whitelist;
    cout << "[Access] whitelist " << (g_whitelistOn ? "ON" : "off") << " (" << g_whitelist.size() << " entries), "
         << g_bans.size() << " banned, max players " << getConfig().maxPlayers << "\n";
}

bool whitelistActive() { return g_whitelistOn; }
void setWhitelistActive(bool on) { g_whitelistOn = on; g_whitelistOverride = true; }

string cleanText(const string& text, size_t maxLen) {
    string o;
    for (unsigned char c : text) {
        if (c == '\t') o += ' ';
        else if (c >= 0x20 && c != 0x7F) o += char(c);
    }
    o = trim(o);
    if (o.size() > maxLen) {
        o.resize(maxLen);
        while (!o.empty() && (static_cast<unsigned char>(o.back()) & 0xC0) == 0x80) o.pop_back();   // not in the middle of a character
        if (!o.empty() && static_cast<unsigned char>(o.back()) >= 0xC0) o.pop_back();
    }
    return o;
}

string formatServerMessage(const string& templ, const string& player, int online, int max) {
    string out;
    for (size_t i = 0; i < templ.size();) {
        if (templ.compare(i, 8, "{player}") == 0) { out += player; i += 8; }
        else if (templ.compare(i, 8, "{online}") == 0) { out += to_string(online); i += 8; }
        else if (templ.compare(i, 5, "{max}") == 0) { out += to_string(max); i += 5; }
        else if (templ.compare(i, 2, "\\n") == 0) { out += '\n'; i += 2; }
        else out += templ[i++];
    }
    return out;
}

Verdict checkLogin(const string& rawName, const string& xuid, bool isOperator, int otherPlayers) {
    Verdict v;
    const string name = trim(rawName);

    int b = find(g_bans, name, xuid);
    if (b >= 0) {
        refresh(g_bans, b, kBanFile, true, name, xuid);
        const Entry& e = g_bans[size_t(b)];
        v.allowed = false;
        v.message = "You are banned from this server." + (e.reason.empty() ? string() : "\nReason: " + e.reason);
        return v;
    }
    if (g_whitelistOn && !isOperator) {
        int w = find(g_whitelist, name, xuid);
        if (w < 0) {
            v.allowed = false;
            v.message = "You are not on the whitelist of this server.";
            return v;
        }
        refresh(g_whitelist, w, kWhitelistFile, false, name, xuid);
    }
    const int max = getConfig().maxPlayers;
    if (!isOperator && otherPlayers >= max) {
        v.allowed = false;
        v.serverFull = true;
        v.message = "The server is full (" + to_string(max) + "/" + to_string(max) + " players).";
        return v;
    }
    return v;
}

Result whitelistAdd(const string& rawName, const string& xuid) {
    const string name = cleanText(rawName, 64);
    if (!validName(name) || (!xuid.empty() && !allDigits(xuid))) return Result::Invalid;
    int i = find(g_whitelist, name, xuid);
    if (i >= 0) {
        if (g_whitelist[size_t(i)].xuid.empty() && !xuid.empty()) { g_whitelist[size_t(i)].xuid = xuid; saveList(kWhitelistFile, g_whitelist, false); }
        return Result::Already;
    }
    g_whitelist.push_back({name, xuid, "", "", ""});
    return saveList(kWhitelistFile, g_whitelist, false) ? Result::Done : Result::Invalid;
}

Result whitelistRemove(const string& nameOrXuid) {
    const string key = trim(nameOrXuid);
    int i = allDigits(key) && key.size() >= 10 ? find(g_whitelist, "", key) : find(g_whitelist, key, "");
    if (i < 0) return Result::NotFound;
    g_whitelist.erase(g_whitelist.begin() + i);
    return saveList(kWhitelistFile, g_whitelist, false) ? Result::Done : Result::Invalid;
}

vector<string> whitelistNames() {
    vector<string> v;
    for (const Entry& e : g_whitelist) v.push_back(e.name.empty() ? e.xuid : e.name);
    sort(v.begin(), v.end(), [](const string& a, const string& b) { return lower(a) < lower(b); });
    return v;
}

Result ban(const string& rawName, const string& xuid, const string& reason, const string& by) {
    const string name = cleanText(rawName, 64);
    if ((!validName(name) && xuid.empty()) || (!xuid.empty() && !allDigits(xuid))) return Result::Invalid;
    int i = find(g_bans, name, xuid);
    if (i >= 0) return Result::Already;
    g_bans.push_back({name, xuid, cleanText(reason, 200), cleanText(by, 64), now()});
    return saveList(kBanFile, g_bans, true) ? Result::Done : Result::Invalid;
}

Result unban(const string& nameOrXuid) {
    const string key = trim(nameOrXuid);
    int i = allDigits(key) && key.size() >= 10 ? find(g_bans, "", key) : find(g_bans, key, "");
    if (i < 0) return Result::NotFound;
    g_bans.erase(g_bans.begin() + i);
    return saveList(kBanFile, g_bans, true) ? Result::Done : Result::Invalid;
}

bool isBanned(const string& name, const string& xuid, BanEntry* out) {
    int i = find(g_bans, trim(name), xuid);
    if (i < 0) return false;
    if (out) { const Entry& e = g_bans[size_t(i)]; *out = {e.name, e.xuid, e.reason, e.by, e.date}; }
    return true;
}

vector<BanEntry> bans() {
    vector<BanEntry> v;
    for (const Entry& e : g_bans) v.push_back({e.name, e.xuid, e.reason, e.by, e.date});
    return v;
}

}  // namespace joinrules
