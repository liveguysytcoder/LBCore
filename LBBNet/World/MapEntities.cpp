#include "MapEntities.h"
#include "Dimension.h"
#include "NbtTree.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/ItemStackIO.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <tuple>

using namespace std;

namespace {

constexpr int64_t kIdBase = 3000000;     // players 2+, falling blocks 100000+, dropped items 1000000+
constexpr size_t kMaxEntities = 20000;
constexpr size_t kMaxLogLines = 40;

vector<MapEntity> g_entities;
map<tuple<int, int32_t, int32_t>, vector<size_t>> g_byChunk;

bool number(const Tag& t, double& out) {
    switch (t.type) {
        case 1: case 2: case 3: case 4: out = double(t.i); return true;
        case 5: { float f; const int32_t b = int32_t(t.i); memcpy(&f, &b, 4); out = f; return true; }
        case 6: { double d; const int64_t b = t.i; memcpy(&d, &b, 8); out = d; return true; }
        default: return false;
    }
}

// A list of `n` numbers (floats or doubles, as different versions saved them).
bool numberList(const Tag* t, size_t n, double* out) {
    if (!t || t->type != 9 || t->list.size() < n) return false;
    for (size_t i = 0; i < n; i++) if (!number(t->list[i], out[i]) || !std::isfinite(out[i])) return false;
    return true;
}

string stringOf(const Tag& c, const char* key) {
    const Tag* t = c.get(key);
    return t && t->type == 8 ? t->s : string();
}

bool intOf(const Tag& c, const char* key, int64_t& out) {
    const Tag* t = c.get(key);
    if (!t || t->type < 1 || t->type > 4) return false;
    out = t->i;
    return true;
}

string lowerKey(const string& s) { // "Prairie_Ride" == "prairie ride" == "PRAIRIERIDE"
    string r;
    for (unsigned char c : s) if (c != '_' && c != ' ') r += char(tolower(c));
    return r;
}

// Every painting motive of the game. Anything else (removed or add-on motives) is not sent, because a
// client given an unknown motive may fail to render the painting.
bool knownMotive(const string& motive) {
    static const set<string> known = {
        "kebab", "aztec", "alban", "aztec2", "bomb", "plant", "wasteland", "wanderer", "graham", "pool", "courbet",
        "sunset", "sea", "creebet", "match", "bust", "stage", "void", "skullandroses", "wither", "fighters", "skeleton",
        "donkeykong", "pointer", "pigscene", "burningskull",
        "backyard", "baroque", "bouquet", "cavebird", "changing", "cotan", "dennis", "endboss", "fern", "finding",
        "humble", "lowmist", "meditative", "orb", "owlemons", "passage", "pond", "prairieride", "sunflowers", "tides",
        "unpacked"};
    return known.count(lowerKey(motive)) > 0;
}

// Legacy saves have no "identifier", only a numeric "id" whose low byte is the entity type.
string identifierOf(const Tag& e) {
    string ident = stringOf(e, "identifier");
    if (ident.empty()) {
        const Tag* id = e.get("id");
        if (id && id->type >= 1 && id->type <= 4) {
            const int type = int(id->i & 0xFF);
            if (type == 61) ident = "minecraft:armor_stand";
            else if (type == 83) ident = "minecraft:painting";
        } else if (id && id->type == 8) {
            const string k = lowerKey(id->s);
            if (k == "armorstand") ident = "minecraft:armor_stand";
            else if (k == "painting") ident = "minecraft:painting";
        }
    }
    if (!ident.empty() && ident.find(':') == string::npos) ident = "minecraft:" + ident;
    return ident;
}

void readItem(const Tag* list, size_t index, ChestItem& out) {
    if (!list || list->type != 9 || index >= list->list.size()) return;
    ChestItem ci;
    if (savedItemFromTag(list->list[index], ci)) out = std::move(ci);
}

struct Parser {
    const function<void(const string&)>& log;
    MapEntityStats& stats;
    size_t lines = 0;
    set<int64_t> seenIds;
    set<string> seenPlaces;

    Parser(const function<void(const string&)>& l, MapEntityStats& s) : log(l), stats(s) {}

    void warn(const string& s) {
        if (lines < kMaxLogLines) log(s);
        else if (lines == kMaxLogLines) log("further problems are not listed");
        lines++;
    }

    int dimension = 0;       // of the entity being read

    void one(const Tag& e, int32_t cx, int32_t cz, vector<MapEntity>& out) {
        const string ident = identifierOf(e);
        const bool stand = ident == "minecraft:armor_stand", painting = ident == "minecraft:painting";
        if (!stand && !painting) { stats.otherActors++; return; }
        const string what = stand ? "armor stand" : "painting";
        char where[64];
        snprintf(where, sizeof where, " in chunk %d,%d", cx, cz);

        double pos[3];
        if (!numberList(e.get("Pos"), 3, pos)) { stats.skipped++; warn(what + " without a usable Pos" + where + " skipped"); return; }

        int64_t uid = 0;
        const bool hasUid = intOf(e, "UniqueID", uid);
        char placeKey[96];
        snprintf(placeKey, sizeof placeKey, "%d:%d:%.3f:%.3f:%.3f", dimension, stand ? 0 : 1, pos[0], pos[1], pos[2]);
        if ((hasUid && !seenIds.insert(uid).second) || (!hasUid && !seenPlaces.insert(placeKey).second)) { stats.duplicates++; return; }
        if (out.size() >= kMaxEntities) { stats.skipped++; warn("too many entities, the rest are not shown"); return; }

        MapEntity m;
        m.kind = stand ? MapEntity::Kind::ArmorStand : MapEntity::Kind::Painting;
        m.dimension = dimension;
        m.chunkX = cx;
        m.chunkZ = cz;
        m.x = float(pos[0]); m.y = float(pos[1]); m.z = float(pos[2]);
        double rot[2] = {0, 0};
        numberList(e.get("Rotation"), 2, rot);          // saved as [yaw, pitch]
        m.yaw = float(rot[0]); m.pitch = float(rot[1]);

        if (painting) {
            m.motive = stringOf(e, "Motive");
            if (!knownMotive(m.motive)) {
                stats.skipped++;
                warn("painting with unknown motive \"" + m.motive + "\"" + where + " skipped");
                return;
            }
            int64_t dir = -1;
            if (!intOf(e, "Direction", dir) && !intOf(e, "Facing", dir) && !intOf(e, "Dir", dir)) dir = -1;
            if (dir < 0 || dir > 3) { stats.skipped++; warn("painting without a valid direction" + string(where) + " skipped"); return; }
            m.direction = int(dir);
            stats.paintings++;
        } else {
            if (const Tag* pose = e.get("Pose"); pose && pose->type == 10) {
                int64_t idx = 0;
                if (intOf(*pose, "PoseIndex", idx)) {
                    if (idx >= 0 && idx <= 12) m.pose = int(idx);
                    else warn("armor stand with unknown pose " + to_string(idx) + where + " shown in the default pose");
                }
            }
            m.customName = stringOf(e, "CustomName");
            int64_t vis = 0;
            m.nameVisible = intOf(e, "CustomNameVisible", vis) && vis != 0;
            readItem(e.get("Mainhand"), 0, m.mainhand);
            readItem(e.get("Offhand"), 0, m.offhand);
            for (size_t i = 0; i < 4; i++) readItem(e.get("Armor"), i, m.armor[i]);
            stats.armorStands++;
        }
        out.push_back(std::move(m));
    }
};

// ---- wire format (protocol 2259, checked against Mojang's protocol docs) ----
void metaInt64(vector<uint8_t>& p, uint32_t key, int64_t v) { writeVarInt(p, key); writeVarInt(p, 7); writeUByte(p, 7); writeZigZag64(p, v); }
void metaInt(vector<uint8_t>& p, uint32_t key, int32_t v)   { writeVarInt(p, key); writeVarInt(p, 2); writeUByte(p, 2); writeZigZag32(p, v); }
void metaString(vector<uint8_t>& p, uint32_t key, const string& v) { writeVarInt(p, key); writeVarInt(p, 4); writeUByte(p, 4); writeString(p, v); }

void writeItem(vector<uint8_t>& p, const ChestItem& c) {
    ClientState::ItemStackSlot s;
    s.name = c.name; s.count = c.count; s.aux = c.aux; s.blockRuntimeId = c.blockRuntimeId; s.nbt = c.nbt;
    if (s.count > 0) writeStackDescriptor(p, s); else writeEmptyStackDescriptor(p);
}

} // namespace

vector<MapEntity> parseMapEntities(const ImportedEntityRecords& rec, MapEntityStats& stats,
                                   const function<void(const string&)>& log) {
    vector<MapEntity> out;
    Parser ps(log, stats);
    auto rd32 = [](const string& k, size_t o) {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(k.data()) + o;
        return int32_t(uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
    };

    // 1.18.30 and later: "digp" lists the actor ids of a chunk, "actorprefix"+id holds the actor.
    for (const auto& [key, ids] : rec.actors) {
        if (key.compare(0, 4, "digp") != 0) continue;
        ps.dimension = key.size() == 16 ? rd32(key, 12) : 0;
        if (ps.dimension < 0 || ps.dimension >= kDimensionCount) continue;      // unknown dimension
        const int32_t cx = rd32(key, 4), cz = rd32(key, 8);
        if (ids.size() % 8) ps.warn("a chunk's actor list has a stray " + to_string(ids.size() % 8) + " bytes; ignored");
        for (size_t off = 0; off + 8 <= ids.size(); off += 8) {
            auto it = rec.actors.find("actorprefix" + ids.substr(off, 8));
            if (it == rec.actors.end()) { stats.missingRecords++; continue; }
            size_t o = 0;
            Tag t;
            if (!readNbt(reinterpret_cast<const uint8_t*>(it->second.data()), it->second.size(), o, t) || t.type != 10) {
                stats.skipped++;
                ps.warn("an actor record could not be read; skipped");
                continue;
            }
            ps.one(t, cx, cz, out);
        }
    }
    // Before 1.18.30: every entity of a chunk, one NBT compound after the other.
    for (int dim = 0; dim < kDimensionCount; dim++)
    for (const auto& [chunk, data] : dim == kNether ? rec.netherLegacy : dim == kEnd ? rec.endLegacy : rec.legacy) {
        ps.dimension = dim;
        size_t o = 0;
        while (o < data.size()) {
            Tag t;
            if (!readNbt(reinterpret_cast<const uint8_t*>(data.data()), data.size(), o, t) || t.type != 10) {
                ps.warn("an entity list is damaged after " + to_string(o) + " bytes; the rest is skipped");
                break;
            }
            ps.one(t, chunk.first, chunk.second, out);
        }
    }
    for (size_t i = 0; i < out.size(); i++) out[i].id = kIdBase + int64_t(i);
    return out;
}

void loadMapEntities(ImportedEntityRecords&& records) {
    g_entities.clear();
    g_byChunk.clear();
    try {
        MapEntityStats st;
        g_entities = parseMapEntities(records, st, [](const string& s) { cout << "[MapEntities] " << s << "\n"; });
        for (size_t i = 0; i < g_entities.size(); i++) g_byChunk[{g_entities[i].dimension, g_entities[i].chunkX, g_entities[i].chunkZ}].push_back(i);
        cout << "[MapEntities] " << st.armorStands << " armor stands and " << st.paintings << " paintings loaded";
        if (st.skipped) cout << ", " << st.skipped << " skipped";
        if (st.duplicates) cout << ", " << st.duplicates << " duplicates ignored";
        if (st.missingRecords) cout << ", " << st.missingRecords << " listed actors missing from the map";
        cout << " (" << st.otherActors << " other actors are not shown)\n";
    } catch (const exception& e) {
        cout << "[MapEntities] WARNING: could not read the map's entities: " << e.what() << "\n";
        g_entities.clear();
        g_byChunk.clear();
    }
}

const vector<MapEntity>& mapEntities() { return g_entities; }

const vector<size_t>* mapEntitiesInChunk(int32_t cx, int32_t cz, int dimension) {
    auto it = g_byChunk.find({dimension, cx, cz});
    return it == g_byChunk.end() ? nullptr : &it->second;
}

vector<vector<uint8_t>> mapEntityAddPackets(const MapEntity& e) {
    vector<vector<uint8_t>> out;
    vector<uint8_t> p;
    if (e.kind == MapEntity::Kind::Painting) {
        writeVarInt(p, 22);                                  // AddPainting
        writeZigZag64(p, e.id);
        writeVarInt64(p, uint64_t(e.id));
        writeFloat(p, e.x); writeFloat(p, e.y); writeFloat(p, e.z);
        writeZigZag32(p, e.direction);
        writeString(p, e.motive);
        out.push_back(std::move(p));
        return out;
    }
    writeVarInt(p, 13);                                      // AddActor
    writeZigZag64(p, e.id);
    writeVarInt64(p, uint64_t(e.id));
    writeString(p, "minecraft:armor_stand");
    writeFloat(p, e.x); writeFloat(p, e.y); writeFloat(p, e.z);
    writeFloat(p, 0); writeFloat(p, 0); writeFloat(p, 0);    // velocity
    writeFloat(p, e.pitch); writeFloat(p, e.yaw);            // rotation: pitch, yaw
    writeFloat(p, e.yaw);                                    // head yaw
    writeFloat(p, e.yaw);                                    // body yaw
    writeVarInt(p, 0);                                       // attributes
    int64_t flags = (int64_t(1) << 48) | (int64_t(1) << 49); // has collision, has gravity
    if (!e.customName.empty()) flags |= int64_t(1) << 14;    // can show name tag
    if (!e.customName.empty() && e.nameVisible) flags |= int64_t(1) << 15;
    const bool pose = e.pose > 0;
    writeVarInt(p, 1 + (e.customName.empty() ? 0 : 1) + (pose ? 1 : 0));
    metaInt64(p, 0, flags);                                  // entries ascending by key
    if (!e.customName.empty()) metaString(p, 4, e.customName);
    if (pose) metaInt(p, 79, e.pose);
    writeVarInt(p, 0);                                       // synched properties: ints
    writeVarInt(p, 0);                                       // synched properties: floats
    writeVarInt(p, 0);                                       // links
    writeBool(p, false);                                     // passenger block data
    out.push_back(std::move(p));

    if (e.mainhand.count > 0) {
        vector<uint8_t> q;
        writeVarInt(q, 31);                                  // MobEquipment
        writeVarInt64(q, uint64_t(e.id));
        writeItem(q, e.mainhand);
        writeUByte(q, 0); writeUByte(q, 0); writeUByte(q, 0);       // slot, selected slot, container: inventory
        out.push_back(std::move(q));
    }
    if (e.offhand.count > 0) {
        vector<uint8_t> q;
        writeVarInt(q, 31);
        writeVarInt64(q, uint64_t(e.id));
        writeItem(q, e.offhand);
        writeUByte(q, 1); writeUByte(q, 1); writeUByte(q, 119);     // container: offhand
        out.push_back(std::move(q));
    }
    bool anyArmor = false;
    for (const auto& a : e.armor) anyArmor = anyArmor || a.count > 0;
    if (anyArmor) {
        vector<uint8_t> q;
        writeVarInt(q, 32);                                  // MobArmorEquipment: head, chest, legs, feet, body
        writeVarInt64(q, uint64_t(e.id));
        for (const auto& a : e.armor) writeItem(q, a);
        writeEmptyStackDescriptor(q);
        out.push_back(std::move(q));
    }
    return out;
}

vector<uint8_t> mapEntityRemovePacket(const MapEntity& e) {
    vector<uint8_t> p;
    writeVarInt(p, 14);                                      // RemoveActor
    writeZigZag64(p, e.id);
    return p;
}
