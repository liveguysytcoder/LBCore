#include "Permissions.h"
#include "FileUtil.h"
#include "../Packets/JsonLite.h"
#include "../../Config/Config.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iostream>
#include <vector>

using namespace std;

namespace perm {

namespace {

struct Entry {
    string name;   // as last seen
    string xuid;   // may be empty until the player has joined once
    Level level = Member;
};

vector<Entry> g_entries;
const char* kFile = "permissions.json";

string lower(string s) {
    transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

bool allDigits(const string& s) {
    return !s.empty() && all_of(s.begin(), s.end(), [](unsigned char c) { return isdigit(c); });
}

string escape(const string& s) {
    string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}

Level parseLevel(const string& v, Level fallback) {
    string s = lower(v);
    if (s == "operator" || s == "op" || s == "2") return Operator;
    if (s == "member" || s == "1") return Member;
    if (s == "visitor" || s == "0") return Visitor;
    return fallback;
}

Level defaultLevel() { return parseLevel(getConfig().defaultPermission, Member); }

Entry* findByXuid(const string& xuid) {
    if (xuid.empty()) return nullptr;
    for (auto& e : g_entries) if (e.xuid == xuid) return &e;
    return nullptr;
}

Entry* findByName(const string& name) {
    if (name.empty()) return nullptr;
    string n = lower(name);
    for (auto& e : g_entries) if (lower(e.name) == n) return &e;
    return nullptr;
}

void save() {
    string tmp = string(kFile) + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { cout << "[Permissions] WARNING: cannot write " << kFile << "\n"; return; }
    fputs("[\n", f);
    for (size_t i = 0; i < g_entries.size(); i++) {
        const Entry& e = g_entries[i];
        fprintf(f, "  {\"permission\":\"%s\",\"xuid\":\"%s\",\"name\":\"%s\"}%s\n",
                levelName(e.level), escape(e.xuid).c_str(), escape(e.name).c_str(),
                i + 1 < g_entries.size() ? "," : "");
    }
    fputs("]\n", f);
    fclose(f);
    if (!replaceFile(tmp, kFile)) cout << "[Permissions] WARNING: could not replace " << kFile << "\n";
}

}  // namespace

const char* levelName(Level l) {
    switch (l) {
        case Operator: return "operator";
        case Visitor:  return "visitor";
        default:       return "member";
    }
}

void load() {
    g_entries.clear();
    FILE* f = fopen(kFile, "rb");
    if (f) {
        string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        fclose(f);
        size_t pos = 0;
        while ((pos = text.find('{', pos)) != string::npos) {
            size_t end = text.find('}', pos);
            if (end == string::npos) break;
            string obj = text.substr(pos, end - pos + 1);
            Entry e;
            e.level = parseLevel(jsonExtractString(obj, "permission"), Member);
            e.xuid = jsonExtractString(obj, "xuid");
            e.name = jsonExtractString(obj, "name");
            if (!e.xuid.empty() || !e.name.empty()) g_entries.push_back(e);
            pos = end + 1;
        }
    }

    // operators= from server.properties: only ADDED when no entry exists yet, so a later
    // /deop is never silently undone by this list.
    bool added = false;
    string list = getConfig().operators, tok;
    for (size_t i = 0; i <= list.size(); i++) {
        if (i == list.size() || list[i] == ',') {
            size_t a = tok.find_first_not_of(" \t"), b = tok.find_last_not_of(" \t");
            string t = (a == string::npos) ? "" : tok.substr(a, b - a + 1);
            tok.clear();
            if (t.empty()) continue;
            bool isXuid = allDigits(t) && t.size() >= 10;
            if (isXuid ? findByXuid(t) : findByName(t)) continue;
            Entry e;
            e.level = Operator;
            (isXuid ? e.xuid : e.name) = t;
            g_entries.push_back(e);
            added = true;
        } else {
            tok += list[i];
        }
    }
    if (added || !f) save();

    int ops = 0;
    for (auto& e : g_entries) if (e.level == Operator) ops++;
    cout << "[Permissions] " << g_entries.size() << " entries (" << ops << " operators), default level: "
         << levelName(defaultLevel()) << "\n";
}

Level levelFor(const ClientState& s) {
    if (const Entry* e = findByXuid(s.xuid)) return e->level;
    if (const Entry* e = findByName(s.displayName)) return e->level;
    return defaultLevel();
}

Level levelForName(const string& name, const string& xuid) {
    if (const Entry* e = findByXuid(xuid)) return e->level;
    if (const Entry* e = findByName(name)) return e->level;
    return defaultLevel();
}

void applyOnLogin(ClientState& s) {
    Entry* e = findByXuid(s.xuid);
    if (!e) e = findByName(s.displayName);
    if (e) {
        bool dirty = false;
        if (e->xuid.empty() && !s.xuid.empty()) { e->xuid = s.xuid; dirty = true; }   // bind XUID
        if (!s.displayName.empty() && e->name != s.displayName) { e->name = s.displayName; dirty = true; }
        if (dirty) save();
        s.isOperator = (e->level == Operator);
    } else {
        s.isOperator = (defaultLevel() == Operator);
    }
}

bool setLevel(const string& name, const string& xuid, Level level) {
    Entry* e = findByXuid(xuid);
    if (!e) e = findByName(name);
    if (e) {
        if (e->level == level && (xuid.empty() || e->xuid == xuid)) return false;
        e->level = level;
        if (e->xuid.empty()) e->xuid = xuid;
        if (!name.empty()) e->name = name;
    } else {
        if (level == defaultLevel()) return false;           // nothing to record
        Entry n;
        n.name = name; n.xuid = xuid; n.level = level;
        g_entries.push_back(n);
    }
    save();
    return true;
}

std::vector<std::string> operatorNames() {
    std::vector<std::string> out;
    for (const auto& e : g_entries) if (e.level == Operator) out.push_back(e.name.empty() ? e.xuid : e.name);
    return out;
}

}  // namespace perm
