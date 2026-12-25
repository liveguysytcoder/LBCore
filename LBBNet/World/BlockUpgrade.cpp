#include "BlockUpgrade.h"
#include "BlockSchema.h"
#include "../Packets/BlockHash.h"
#include <algorithm>
#include <cstdlib>
#include <unordered_map>
#include <vector>

using namespace std;

namespace {

using States = map<string, Tag>;

// Splits and keeps empty fields.
vector<string> split(const string& s, char sep) {
    vector<string> out;
    size_t p = 0;
    for (size_t e; (e = s.find(sep, p)) != string::npos; p = e + 1) out.push_back(s.substr(p, e - p));
    out.push_back(s.substr(p));
    return out;
}

Tag value(const string& v) { // "b0" / "i3" / "seast"
    Tag t;
    t.type = v[0] == 'b' ? 1 : v[0] == 'i' ? 3 : 8;
    if (t.type == 8) t.s = v.substr(1);
    else t.i = atoll(v.c_str() + 1);
    return t;
}
string text(const Tag& t) { return t.type == 8 ? t.s : to_string(t.i); }
bool same(const Tag& a, const Tag& b) { return a.type == b.type && a.i == b.i && a.s == b.s; }

States parseStates(const string& s) {
    States out;
    if (s.empty()) return out;
    for (const auto& kv : split(s, ';')) {
        const size_t eq = kv.find('=');
        out[kv.substr(0, eq)] = value(kv.substr(eq + 1));
    }
    return out;
}

// ---------------------------------------------------------------- what the client knows
using Layout = map<string, vector<Tag>>; // key -> allowed values, default first

const map<string, Layout>& palette() {
    static const map<string, Layout> m = [] {
        map<string, Layout> out;
        for (size_t r = 0; r < kBlockSchemaRowCount; r++) {
            const string row = kBlockSchemaRows[r];
            const size_t bar = row.find('|');
            Layout& l = out[row.substr(0, bar)];
            if (bar + 1 == row.size()) continue;
            for (const auto& kv : split(row.substr(bar + 1), ';')) {
                const size_t eq = kv.find('=');
                for (const auto& v : split(kv.substr(eq + 1), ',')) l[kv.substr(0, eq)].push_back(value(v));
            }
        }
        return out;
    }();
    return m;
}

// ---------------------------------------------------------------- upgrade rules
struct Flat { string key, prefix, suffix; map<string, string> remap; };
struct StateRule { States match, set; vector<string> copy; string newName; Flat flat; };
struct Changes {
    vector<pair<string, Tag>> added;
    vector<string> removed;
    vector<pair<string, string>> renamed;
    map<string, vector<pair<Tag, Tag>>> values; // by old property name
    Flat flat;                                  // key empty: none
    vector<StateRule> stateRules;               // most specific first
};
struct Schema { int32_t version; map<string, string> ids; map<string, Changes> blocks; };

Flat parseFlat(const vector<string>& f, size_t i) {
    Flat out{f[i], f[i + 1], f[i + 2], {}};
    if (!f[i + 3].empty())
        for (const auto& kv : split(f[i + 3], ',')) out.remap[kv.substr(0, kv.find('='))] = kv.substr(kv.find('=') + 1);
    return out;
}
string flatName(const Flat& f, const Tag& v) {
    auto r = f.remap.find(text(v));
    return f.prefix + (r == f.remap.end() ? text(v) : r->second) + f.suffix;
}

const vector<Schema>& schemas() {
    static const vector<Schema> all = [] {
        vector<Schema> out;
        for (size_t r = 0; r < kUpgradeRuleRowCount; r++) {
            const auto f = split(kUpgradeRuleRows[r], '\t');
            if (f[0] == "V") { out.push_back({int32_t(atoi(f[1].c_str())), {}, {}}); continue; }
            if (f[0] == "I") { out.back().ids[f[1]] = f[2]; continue; }
            Changes& c = out.back().blocks[f[1]];
            if (f[0] == "A") c.added.push_back({f[2], value(f[3])});
            else if (f[0] == "D") c.removed.push_back(f[2]);
            else if (f[0] == "N") c.renamed.push_back({f[2], f[3]});
            else if (f[0] == "M") c.values[f[2]].push_back({value(f[3]), value(f[4])});
            else if (f[0] == "F") c.flat = parseFlat(f, 2);
            else if (f[0] == "S") {
                StateRule s;
                s.match = parseStates(f[2]);
                s.set = parseStates(f[3]);
                if (!f[4].empty()) s.copy = split(f[4], ',');
                s.newName = f[5];
                if (s.newName.empty()) s.flat = parseFlat(f, 6);
                c.stateRules.push_back(std::move(s));
            }
        }
        return out;
    }();
    return all;
}

void apply(const Schema& schema, string& name, States& st) {
    auto id = schema.ids.find(name);
    auto found = schema.blocks.find(name);
    if (found == schema.blocks.end()) {
        if (id != schema.ids.end()) name = id->second;
        return;
    }
    const Changes& c = found->second;
    // A matching whole-state rule replaces every other rule.
    for (const auto& r : c.stateRules) {
        const bool match = all_of(r.match.begin(), r.match.end(), [&](const auto& kv) {
            auto it = st.find(kv.first);
            return it != st.end() && same(it->second, kv.second);
        });
        if (!match) continue;
        States next = r.set;
        for (const auto& k : r.copy)
            if (st.count(k)) next[k] = st[k];
        if (!r.newName.empty()) name = r.newName;
        else if (st.count(r.flat.key)) name = flatName(r.flat, st[r.flat.key]);
        st = std::move(next);
        return;
    }
    string newName = id == schema.ids.end() ? name : id->second;
    for (const auto& [k, v] : c.added) st.emplace(k, v);
    for (const auto& k : c.removed) st.erase(k);
    auto remap = [&](const string& oldKey, Tag v) {
        auto m = c.values.find(oldKey);
        if (m != c.values.end())
            for (const auto& [from, to] : m->second)
                if (same(from, v)) return to;
        return v;
    };
    States renamed;
    for (const auto& [from, to] : c.renamed) {
        auto it = st.find(from);
        if (it == st.end()) continue;
        renamed[to] = remap(from, it->second);
        st.erase(it);
    }
    if (!c.flat.key.empty() && st.count(c.flat.key)) {
        newName = flatName(c.flat, st[c.flat.key]);
        st.erase(c.flat.key);
    }
    for (auto& [k, v] : st) v = remap(k, v);
    for (auto& [k, v] : renamed) st[k] = v;
    name = newName;
}

void upgrade(string& name, States& st, int32_t version) {
    static const map<int32_t, int> perVersion = [] {
        map<int32_t, int> m;
        for (const auto& s : schemas()) m[s.version]++;
        return m;
    }();
    for (const auto& s : schemas()) {
        // Mojang sometimes changes blocks without raising the version; only then re-check an equal one.
        if (version > s.version || (version == s.version && perVersion.at(s.version) == 1)) continue;
        apply(s, name, st);
    }
}

bool endsWith(const string& n, const string& suf) {
    return n.size() >= suf.size() && n.compare(n.size() - suf.size(), suf.size(), suf) == 0;
}

// True if name + states is already exactly a block the client has.
bool isCurrent(const string& name, const States& st) {
    auto it = palette().find(name);
    if (it == palette().end() || it->second.size() != st.size()) return false;
    for (const auto& [k, allowed] : it->second) {
        auto v = st.find(k);
        if (v == st.end() || none_of(allowed.begin(), allowed.end(), [&](const Tag& a) { return same(a, v->second); })) return false;
    }
    return true;
}

// Fits the upgraded block to the client's layout. `saved` = the states as they were stored.
BlockDesc finish(const string& name, const States& st, const States& saved) {
    BlockDesc out;
    out.name = name;
    auto found = palette().find(name);
    if (found == palette().end()) {
        out.known = false;
        return out;
    }
    for (const auto& [key, allowed] : found->second) {
        auto it = st.find(key);
        const Tag* match = nullptr;
        if (it != st.end())
            for (const Tag& a : allowed) {
                // Byte and int are interchangeable if the value fits; the client's type is what gets sent.
                const bool numbers = a.type != 8 && it->second.type != 8;
                if (same(a, it->second) || (numbers && a.i == it->second.i)) { match = &a; break; }
            }
        out.states[key] = match ? *match : allowed.front();
        if (it != st.end() && !match)
            out.note = name + ": unsupported value " + key + "=" + text(it->second) + ", default used";
        // Not saved by the map: work it out from the neighbours.
        if (saved.count(key)) continue;
        if (key == "minecraft:corner") out.needsCorner = true;
        if ((key.compare(0, 21, "minecraft:connection_") == 0 && name != "minecraft:fire") ||
            key.compare(0, 16, "wall_connection_") == 0 || key == "redstone_north")
            out.needsConnections = true;
    }
    for (const auto& kv : st)
        if (!found->second.count(kv.first)) out.note = name + ": state " + kv.first + " is not supported by the client, dropped";
    return out;
}

string qualified(const string& n) { return n.find(':') == string::npos ? "minecraft:" + n : n; }

// {1.12 name, data value} -> {1.12 name, states}
const map<pair<string, int>, pair<string, States>>& legacyStates() {
    static const map<pair<string, int>, pair<string, States>> m = [] {
        map<pair<string, int>, pair<string, States>> out;
        for (size_t r = 0; r < kLegacyStateRowCount; r++) {
            const auto f = split(kLegacyStateRows[r], '\t');
            out[{f[0], atoi(f[1].c_str())}] = {f[2], parseStates(f[3])};
        }
        return out;
    }();
    return m;
}

BlockDesc fromDataValue(const string& name, int meta) {
    const auto& table = legacyStates();
    auto it = table.find({name, meta});
    string note;
    if (it == table.end()) {
        it = table.find({name, 0});
        if (it != table.end()) note = name + ": unknown data value " + to_string(meta) + ", 0 used";
    }
    string n = name;
    States st, saved;
    if (it != table.end()) {
        n = it->second.first;
        st = it->second.second;
        upgrade(n, st, kLegacyStateVersion);
    } else if (palette().count(name)) { // no old data value table entry, but the name is still current
        upgrade(n, st, kLegacyStateVersion);
    }
    BlockDesc out = finish(n, st, saved);
    out.needsDoorHalf = endsWith(out.name, "_door") && !endsWith(out.name, "trapdoor");
    if (!note.empty()) out.note = note;
    return out;
}

} // namespace

BlockDesc upgradePaletteEntry(const Tag& entry) {
    const Tag* name = entry.get("name");
    if (!name || name->s.empty()) { BlockDesc b; b.name = "?"; b.known = false; return b; }
    string n = qualified(name->s);
    const Tag* states = entry.get("states");
    if (!states) {
        const Tag* val = entry.get("val");
        return fromDataValue(n, val ? int(val->i) : 0);
    }
    const Tag* version = entry.get("version");
    States st = states->fields;
    // Without a version nothing says how old it is: leave a block that is already valid alone.
    if (version || !isCurrent(n, st)) upgrade(n, st, version ? int32_t(version->i) : 0);
    return finish(n, st, states->fields);
}

BlockDesc upgradeLegacyBlock(int id, int meta) {
    static const map<int, string> ids = [] {
        map<int, string> m;
        for (size_t r = 0; r < kLegacyIdRowCount; r++) {
            const auto f = split(kLegacyIdRows[r], '\t');
            m.emplace(atoi(f[0].c_str()), f[1]);
        }
        return m;
    }();
    auto it = ids.find(id);
    if (it == ids.end()) { BlockDesc b; b.name = "legacy id " + to_string(id); b.known = false; return b; }
    return fromDataValue(it->second, meta);
}

int32_t blockDescHash(const BlockDesc& b) {
    vector<pair<string, BlockStateValue>> st;
    for (const auto& [k, v] : b.states) {
        if (v.type == 1) st.push_back({k, BlockStateValue::ofByte(int8_t(v.i))});
        else if (v.type == 3) st.push_back({k, BlockStateValue::ofInt(int32_t(v.i))});
        else if (v.type == 8) st.push_back({k, BlockStateValue::ofString(v.s)});
    }
    return computeBlockHash(b.name, st);
}

bool decodeBlockHash(const string& name, int32_t hash, BlockDesc& out) {
    static unordered_map<string, unordered_map<int32_t, BlockDesc>> cache;
    auto found = cache.find(name);
    if (found == cache.end()) {
        const auto layout = palette().find(name);
        if (layout == palette().end()) return false;
        size_t combinations = 1;
        for (const auto& kv : layout->second) {
            combinations *= kv.second.size();
            if (combinations > 4096) return false;
        }
        unordered_map<int32_t, BlockDesc> table;
        for (size_t n = 0; n < combinations; n++) {
            BlockDesc b;
            b.name = name;
            size_t rest = n;
            for (const auto& [key, allowed] : layout->second) {
                b.states[key] = allowed[rest % allowed.size()];
                rest /= allowed.size();
            }
            table.emplace(blockDescHash(b), std::move(b));
        }
        found = cache.emplace(name, std::move(table)).first;
    }
    const auto state = found->second.find(hash);
    if (state == found->second.end()) return false;
    out = state->second;
    return true;
}
