#include "MobSave.h"
#include "Dimension.h"
#include "WorldState.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>

using namespace std;

namespace mobs {
namespace {

string g_dir;
bool g_imported = false;
uint64_t g_savedRevision = 0;
string g_savedSignature;
chrono::steady_clock::time_point g_lastSave;
map<int64_t, Tag> g_source;                 // the map's own record, kept so that data we do not use is not lost
vector<Tag> g_unknown[kDimensionCount];

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag real(float f) { int32_t b; memcpy(&b, &f, 4); return num(5, b); }
Tag text(const string& v) { Tag t; t.type = 8; t.s = v; return t; }

bool number(const Tag* t, float& out) {
    if (!t) return false;
    double v = 0;
    if (t->type >= 1 && t->type <= 4) v = double(t->i);
    else if (t->type == 5) { float f; const int32_t b = int32_t(t->i); memcpy(&f, &b, 4); v = f; }
    else if (t->type == 6) { const int64_t b = t->i; memcpy(&v, &b, 8); }
    else return false;
    if (!std::isfinite(v) || fabs(v) > 3e7) return false;
    out = float(v);
    return true;
}
float numberOr(const Tag& c, const char* key, float other) { float v; return number(c.get(key), v) ? v : other; }
string stringOf(const Tag& c, const char* key) { const Tag* t = c.get(key); return t && t->type == 8 ? t->s : string(); }

// "minecraft:zombie", a legacy string id, or the legacy numeric id whose low byte is the type.
string identifierOf(const Tag& e) {
    string ident = stringOf(e, "identifier");
    const Tag* id = e.get("id");
    if (ident.empty() && id && id->type == 8) ident = id->s;
    if (ident.empty() && id && id->type >= 1 && id->type <= 4) {
        static const map<int, const char*> kLegacy = {{10, "chicken"}, {11, "cow"}, {12, "pig"}, {13, "sheep"},
                                                      {32, "zombie"}, {33, "creeper"}, {34, "skeleton"}, {35, "spider"}};
        const auto found = kLegacy.find(int(id->i & 0xFF));
        ident = found != kLegacy.end() ? found->second : "legacy_type_" + to_string(id->i & 0xFF);
    }
    for (char& ch : ident) ch = char(tolower(static_cast<unsigned char>(ch)));
    if (!ident.empty() && ident.find(':') == string::npos) ident = "minecraft:" + ident;
    return ident;
}

float mapHealth(const Tag& e) {
    if (const Tag* list = e.get("Attributes"); list && list->type == 9)
        for (const Tag& a : list->list)
            if (a.type == 10 && stringOf(a, "Name") == "minecraft:health") return numberOr(a, "Current", -1);
    return numberOr(e, "Health", -1);
}

Tag toTag(const Mob& m) {
    Tag t;
    t.type = 10;
    t.fields["Type"] = text(m.type);
    t.fields["x"] = real(m.x); t.fields["y"] = real(m.y); t.fields["z"] = real(m.z);
    t.fields["Yaw"] = real(m.yaw); t.fields["HeadYaw"] = real(m.headYaw);
    t.fields["Health"] = real(m.health);
    t.fields["Name"] = text(m.name);
    t.fields["NameVisible"] = num(1, m.nameVisible);
    t.fields["Natural"] = num(1, m.natural);
    t.fields["Fire"] = num(3, m.fireTicks);
    const auto source = g_source.find(m.id);
    if (source != g_source.end()) t.fields["MapData"] = source->second;
    return t;
}

bool fromTag(const Tag& t, int dimension, Mob& m) {
    if (t.type != 10) return false;
    m.type = stringOf(t, "Type");
    m.dimension = dimension;
    if (!number(t.get("x"), m.x) || !number(t.get("y"), m.y) || !number(t.get("z"), m.z)) return false;
    m.yaw = numberOr(t, "Yaw", 0);
    m.headYaw = numberOr(t, "HeadYaw", m.yaw);
    m.health = numberOr(t, "Health", -1);
    m.name = stringOf(t, "Name").substr(0, 256);
    m.nameVisible = numberOr(t, "NameVisible", 0) != 0;
    m.natural = numberOr(t, "Natural", 0) != 0;
    m.fireTicks = int(max(0.0f, min(numberOr(t, "Fire", 0), 1200.0f)));
    return true;
}

// What would be written, roughly: enough to tell whether writing is worth it.
string signature() {
    string s;
    for (const auto& [id, m] : all())
        s += to_string(id) + ':' + to_string(long(m.x * 8)) + ',' + to_string(long(m.y * 8)) + ',' +
             to_string(long(m.z * 8)) + ',' + to_string(long(m.health * 2)) + (m.fireTicks ? "f;" : ";");
    return s;
}

}  // namespace

vector<MapMob> parseMapMobs(const ImportedEntityRecords& rec) {
    vector<MapMob> out;
    set<int64_t> seen;
    map<string, int> unsupported;
    int bad = 0;
    const auto one = [&](Tag&& e, int dimension) {
        const string ident = identifierOf(e);
        if (ident == "minecraft:armor_stand" || ident == "minecraft:painting" || ident == "minecraft:legacy_type_61" ||
            ident == "minecraft:legacy_type_83")
            return;                                                     // MapEntities.cpp shows these
        if (resolveType(ident).empty()) { unsupported[ident]++; return; }
        const Tag* pos = e.get("Pos");
        Mob m;
        m.type = ident;
        m.dimension = dimension;
        if (!pos || pos->type != 9 || pos->list.size() < 3 || !number(&pos->list[0], m.x) || !number(&pos->list[1], m.y) ||
            !number(&pos->list[2], m.z)) { bad++; return; }
        if (const Tag* uid = e.get("UniqueID"); uid && uid->type >= 1 && uid->type <= 4 && !seen.insert(uid->i).second) return;
        if (const Tag* rot = e.get("Rotation"); rot && rot->type == 9 && !rot->list.empty()) number(&rot->list[0], m.yaw);
        m.headYaw = m.yaw;
        m.health = mapHealth(e);
        if (m.health == 0) return;                                      // was dying when the map was saved
        m.name = stringOf(e, "CustomName").substr(0, 256);
        m.nameVisible = numberOr(e, "CustomNameVisible", 0) != 0;
        out.push_back({m, std::move(e)});
    };
    const auto rd32 = [](const string& k, size_t o) {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(k.data()) + o;
        return int32_t(uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
    };
    for (const auto& [key, ids] : rec.actors) {
        if (key.compare(0, 4, "digp") != 0) continue;
        const int dimension = key.size() == 16 ? rd32(key, 12) : 0;
        if (dimension < 0 || dimension >= kDimensionCount) continue;
        for (size_t off = 0; off + 8 <= ids.size(); off += 8) {
            const auto it = rec.actors.find("actorprefix" + ids.substr(off, 8));
            if (it == rec.actors.end()) continue;
            size_t o = 0;
            Tag t;
            if (!readNbt(reinterpret_cast<const uint8_t*>(it->second.data()), it->second.size(), o, t) || t.type != 10) bad++;
            else one(std::move(t), dimension);
        }
    }
    for (int dimension = 0; dimension < kDimensionCount; dimension++)
        for (const auto& [chunk, data] : dimension == kNether ? rec.netherLegacy : dimension == kEnd ? rec.endLegacy : rec.legacy) {
            size_t o = 0;
            while (o < data.size()) {
                Tag t;
                if (!readNbt(reinterpret_cast<const uint8_t*>(data.data()), data.size(), o, t) || t.type != 10) { bad++; break; }
                one(std::move(t), dimension);
            }
        }
    for (const auto& [ident, n] : unsupported) cout << "[Mobs] the map has " << n << " x " << ident << ": not supported, not loaded\n";
    if (bad) cout << "[Mobs] " << bad << " unreadable entity record(s) in the map were skipped\n";
    return out;
}

void loadMobs(const string& stateDir, vector<MapMob> fromMap, bool importMap) {
    g_dir = stateDir;
    g_imported = false;
    size_t loaded = 0, imported = 0;
    for (int d = 0; d < kDimensionCount; d++) {
        g_unknown[d].clear();
        Tag root;
        if (!readNbtFile(dimensionDir(g_dir, d) + "/mobs.nbt", root)) continue;
        if (d == kOverworld) g_imported = numberOr(root, "MapImported", 0) != 0;
        const Tag* list = root.get("Mobs");
        if (!list || list->type != 9) { cout << "[Mobs] the " << dimensionName(d) << " mob save has no list; ignored\n"; continue; }
        for (const Tag& t : list->list) {
            Mob m;
            const int64_t id = fromTag(t, d, m) ? restore(m) : 0;
            if (!id) {
                cout << "[Mobs] a saved mob could not be loaded (" << (t.type == 10 ? stringOf(t, "Type") : string("?"))
                     << "); it stays in the file\n";
                g_unknown[d].push_back(t);
                continue;
            }
            if (const Tag* source = t.get("MapData")) g_source[id] = *source;
            loaded++;
        }
    }
    if (!g_imported && importMap) {
        for (MapMob& m : fromMap) {
            const int64_t id = restore(m.mob);
            if (!id) continue;
            g_source[id] = std::move(m.source);
            imported++;
        }
        g_imported = true;
    }
    cout << "[Mobs] " << loaded << " saved mob(s) loaded";
    if (imported) cout << ", " << imported << " taken from the map";
    cout << "\n";
    g_savedRevision = revision() - 1;       // write once, so that the import is recorded
    g_savedSignature.clear();
}

void saveMobs() {
    if (g_dir.empty()) return;
    g_lastSave = chrono::steady_clock::now();
    g_savedRevision = revision();
    g_savedSignature = signature();
    for (auto it = g_source.begin(); it != g_source.end();) it = find(it->first) ? next(it) : g_source.erase(it);
    for (int d = 0; d < kDimensionCount; d++) {
        Tag list;
        list.type = 9;
        list.elemType = 10;
        for (const auto& [id, m] : all())
            if (m.dimension == d && m.deadTicks == 0 && m.health > 0) list.list.push_back(toTag(m));
        for (const Tag& t : g_unknown[d]) list.list.push_back(t);
        const string dir = dimensionDir(g_dir, d), path = dir + "/mobs.nbt";
        error_code ec;
        if (list.list.empty() && d != kOverworld && !filesystem::exists(path, ec)) continue;
        filesystem::create_directories(dir, ec);
        Tag root;
        root.type = 10;
        root.fields["Mobs"] = std::move(list);
        if (d == kOverworld) root.fields["MapImported"] = num(1, g_imported);
        if (!writeNbtFile(path, root)) cout << "[World] WARNING: could not save " << path << "\n";
    }
}

void tickMobSave() {
    if (g_dir.empty()) return;
    if (revision() != g_savedRevision) { saveMobs(); return; }
    if (chrono::steady_clock::now() - g_lastSave < chrono::seconds(5)) return;
    if (signature() != g_savedSignature) saveMobs();
    else g_lastSave = chrono::steady_clock::now();
}

size_t forgetUnknownMobs() {
    size_t n = 0;
    for (auto& list : g_unknown) { n += list.size(); list.clear(); }
    if (n) touch();
    return n;
}

void forgetMobSaveData() {
    g_dir.clear();
    g_source.clear();
    for (auto& list : g_unknown) list.clear();
}

}  // namespace mobs
