#include "Mobs.h"
#include "Dimension.h"
#include "../Packets/DataTypeHelper.h"
#include <cctype>
#include <algorithm>
#include <cmath>

using namespace std;

namespace mobs {
namespace {

const char* const kTypes[] = {"pig", "cow", "sheep", "chicken", "zombie", "skeleton", "spider", "creeper"};
constexpr size_t kHardLimit = 10000;
uint64_t g_revision = 0;

map<int64_t, Mob> g_mobs;
map<int64_t, set<int64_t>> g_shown;     // player entity id -> mob ids that player has been sent
int64_t g_nextId = kIdBase;
int64_t g_lastServed = 0;               // round robin between viewers
int64_t g_lastMoved = 0;                // round robin between mobs

}  // namespace

string resolveType(const string& name) {
    string n;
    for (unsigned char c : name) n += char(tolower(c));
    if (n.rfind("minecraft:", 0) == 0) n.erase(0, 10);
    for (const char* t : kTypes) if (n == t) return "minecraft:" + n;
    return {};
}

string typeList() {
    string s;
    for (const char* t : kTypes) s += (s.empty() ? "" : ", ") + string(t);
    return s;
}

int64_t spawn(const string& type, int dimension, float x, float y, float z, float yaw, int maxMobs) {
    const string ident = resolveType(type);
    if (ident.empty() || dimension < 0 || dimension >= kDimensionCount) return 0;
    if (!isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(yaw) || fabs(x) > 3e7f || fabs(y) > 3e7f || fabs(z) > 3e7f) return 0;
    if (maxMobs <= 0 || g_mobs.size() >= size_t(maxMobs)) return 0;
    Mob m;
    m.id = g_nextId++;
    m.type = ident;
    m.dimension = dimension;
    m.x = x; m.y = y; m.z = z;
    m.yaw = m.headYaw = m.targetYaw = remainderf(yaw, 360.0f);
    m.health = maxHealthOf(ident);
    m.sentX = x; m.sentY = y; m.sentZ = z; m.sentYaw = m.sentHeadYaw = m.yaw;
    g_mobs.emplace(m.id, m);
    g_revision++;
    return m.id;
}

int64_t restore(const Mob& from) {
    const string ident = resolveType(from.type);
    if (ident.empty() || from.dimension < 0 || from.dimension >= kDimensionCount) return 0;
    if (!isfinite(from.x) || !isfinite(from.y) || !isfinite(from.z) || fabs(from.x) > 3e7f || fabs(from.y) > 1e5f ||
        fabs(from.z) > 3e7f || g_mobs.size() >= kHardLimit) return 0;
    Mob m = from;
    m.type = ident;
    m.id = g_nextId++;
    m.yaw = isfinite(m.yaw) ? remainderf(m.yaw, 360.0f) : 0.0f;
    m.headYaw = isfinite(m.headYaw) ? remainderf(m.headYaw, 360.0f) : m.yaw;
    m.targetYaw = m.yaw;
    const float most = maxHealthOf(ident);
    m.health = isfinite(m.health) && m.health > 0 ? min(m.health, most) : most;
    m.sentX = m.x; m.sentY = m.y; m.sentZ = m.z; m.sentYaw = m.yaw; m.sentHeadYaw = m.headYaw;
    g_mobs.emplace(m.id, m);
    g_revision++;
    return m.id;
}

uint64_t revision() { return g_revision; }
void touch() { g_revision++; }

bool remove(int64_t id) {
    if (!g_mobs.erase(id)) return false;
    g_revision++;
    return true;
}    // sync() hides it from whoever has it

size_t removeAll() {
    const size_t n = g_mobs.size();
    g_mobs.clear();
    g_revision++;
    return n;
}

int64_t newestId() { return g_mobs.empty() ? 0 : g_mobs.rbegin()->first; }

const map<int64_t, Mob>& all() { return g_mobs; }

void forgetViewer(int64_t playerEntityId) { g_shown.erase(playerEntityId); }

Mob* find(int64_t id) {
    auto it = g_mobs.find(id);
    return it == g_mobs.end() ? nullptr : &it->second;
}

vector<int64_t> nextBatch(int limit, const function<bool(const Mob&)>& active) {
    vector<int64_t> out;
    auto it = g_mobs.upper_bound(g_lastMoved);
    for (size_t seen = 0; seen < g_mobs.size() && int(out.size()) < limit; seen++, ++it) {
        if (it == g_mobs.end()) it = g_mobs.begin();
        if (active(it->second)) out.push_back(it->first);
    }
    if (!out.empty()) g_lastMoved = out.back();
    return out;
}

bool isShown(int64_t playerEntityId, int64_t mobId) {
    auto it = g_shown.find(playerEntityId);
    return it != g_shown.end() && it->second.count(mobId) > 0;
}

size_t sync(const vector<Viewer>& viewers, int limit, const function<void(int64_t, const Mob*, int64_t)>& emit) {
    set<int64_t> present;
    for (const Viewer& v : viewers) present.insert(v.id);
    for (auto it = g_shown.begin(); it != g_shown.end();) it = present.count(it->first) ? next(it) : g_shown.erase(it);

    struct Op { const Mob* mob; int64_t id; };
    map<int64_t, vector<Op>> pending;                       // ordered by viewer id, for the round robin
    for (const Viewer& v : viewers) {
        set<int64_t>& have = g_shown[v.id];
        set<int64_t> wanted;
        if (v.chunks)
            for (const auto& [id, m] : g_mobs)
                if (m.dimension == v.dimension &&
                    v.chunks->count({int32_t(floorf(m.x / 16.0f)), int32_t(floorf(m.z / 16.0f))}))
                    wanted.insert(id);
        vector<Op> ops;
        for (int64_t id : have) if (!wanted.count(id)) ops.push_back({nullptr, id});     // hides first
        for (int64_t id : wanted) if (!have.count(id)) ops.push_back({&g_mobs.at(id), id});
        if (!ops.empty()) pending[v.id] = std::move(ops);
    }
    if (pending.empty() || limit <= 0) return 0;

    size_t done = 0;
    map<int64_t, size_t> next_;
    auto it = pending.upper_bound(g_lastServed);
    size_t idle = 0;                                        // viewers in a row with nothing left
    while (done < size_t(limit) && idle < pending.size()) {
        if (it == pending.end()) it = pending.begin();
        size_t& i = next_[it->first];
        if (i < it->second.size()) {
            const Op& op = it->second[i++];
            if (op.mob) g_shown[it->first].insert(op.id); else g_shown[it->first].erase(op.id);
            emit(it->first, op.mob, op.id);
            g_lastServed = it->first;
            done++;
            idle = 0;
        } else idle++;
        ++it;
    }
    return done;
}

bool findFooting(int32_t x, float fromY, int32_t z, int32_t minY, int32_t maxY,
                 const function<float(int32_t, int32_t, int32_t)>& top, float& feetY) {
    if (!isfinite(fromY) || fromY < float(minY) || fromY > float(maxY)) return false;
    const int32_t start = int32_t(floorf(fromY + 0.01f));
    const float here = top(x, start, z);
    if (here > 0.0f) {                                      // standing height inside a block: only on a low one
        if (here >= 1.0f) return false;
        feetY = float(start) + here;
        return true;
    }
    for (int32_t y = start - 1; y >= minY && y >= start - 32; y--) {
        const float t = top(x, y, z);
        if (t > 0.0f) { feetY = float(y) + t; return true; }
    }
    return false;
}

vector<uint8_t> addPacket(const Mob& m) {
    vector<uint8_t> p;
    writeVarInt(p, 13);                                     // AddActor (same layout as the armor stand in MapEntities.cpp)
    writeZigZag64(p, m.id);
    writeVarInt64(p, uint64_t(m.id));
    writeString(p, m.type);
    writeFloat(p, m.x); writeFloat(p, m.y); writeFloat(p, m.z);
    writeFloat(p, 0); writeFloat(p, 0); writeFloat(p, 0);   // velocity
    writeFloat(p, 0); writeFloat(p, m.yaw);                 // pitch, yaw
    writeFloat(p, m.headYaw);                               // head yaw
    writeFloat(p, m.yaw);                                   // body yaw
    writeVarInt(p, 0);                                      // attributes
    writeVarInt(p, m.name.empty() ? 4 : 5);                 // actor data: entries in ascending key order
    writeVarInt(p, 0);                                      //   key: Flags
    writeVarInt(p, 7);                                      //   variant index: Int64
    writeUByte(p, 7);                                       //   payload type: Int64
    int64_t flags = int64_t(stateFlags(m));
    if (!m.name.empty()) flags |= int64_t(1) << 14;         // can show name tag
    if (!m.name.empty() && m.nameVisible) flags |= int64_t(1) << 15;
    writeZigZag64(p, flags);
    if (!m.name.empty()) {                                  // key 4: the custom name
        writeVarInt(p, 4);
        writeVarInt(p, 4);
        writeUByte(p, 4);
        writeString(p, m.name);
    }
    // Scale (38) and the hit box (53 width, 54 height), without which the client may not let the mob be hit.
    const Size size = sizeOf(m.type);
    const pair<uint32_t, float> floats[] = {{38, 1.0f}, {53, size.width}, {54, size.height}};
    for (const auto& [key, value] : floats) {
        writeVarInt(p, key);
        writeVarInt(p, 3);                                  //   variant index: Float
        writeUByte(p, 3);                                   //   payload type: Float
        writeFloat(p, value);
    }
    writeVarInt(p, 0);                                      // synched properties: ints
    writeVarInt(p, 0);                                      // synched properties: floats
    writeVarInt(p, 0);                                      // links
    writeBool(p, false);                                    // passenger block data
    return p;
}

bool isHostile(const string& type) {
    return type == "minecraft:zombie" || type == "minecraft:skeleton" || type == "minecraft:spider" ||
           type == "minecraft:creeper";
}

string displayName(const string& type) {
    string n = type.rfind("minecraft:", 0) == 0 ? type.substr(10) : type;
    if (!n.empty()) n[0] = char(toupper(static_cast<unsigned char>(n[0])));
    return n;
}

uint64_t stateFlags(const Mob& m) {
    uint64_t f = (uint64_t(1) << 48) | (uint64_t(1) << 49);     // has collision, has gravity
    if (m.fireTicks > 0) f |= uint64_t(1) << 0;                 // on fire
    if (m.fuse > 0) f |= uint64_t(1) << 10;                     // ignited: the creeper swells
    if (m.climbing) f |= uint64_t(1) << 18;                     // wall climbing
    return f;
}

vector<uint8_t> dataPacket(const Mob& m) {
    vector<uint8_t> p;
    writeVarInt(p, 39);                                     // SetActorData (layout as SetEntityDataPacket.cpp)
    writeVarInt64(p, uint64_t(m.id));
    writeVarInt(p, 1);
    writeVarInt(p, 0);                                      // key: Flags
    writeVarInt(p, 7);
    writeUByte(p, 7);
    int64_t flags = int64_t(stateFlags(m));
    if (!m.name.empty()) flags |= int64_t(1) << 14;
    if (!m.name.empty() && m.nameVisible) flags |= int64_t(1) << 15;
    writeZigZag64(p, flags);
    writeVarInt(p, 0); writeVarInt(p, 0);                   // synched properties
    writeVarInt64(p, 0);                                    // tick
    return p;
}

Size sizeOf(const string& type) {
    if (type == "minecraft:zombie" || type == "minecraft:skeleton") return {0.6f, 1.9f};
    if (type == "minecraft:creeper") return {0.6f, 1.8f};
    if (type == "minecraft:spider") return {1.4f, 0.9f};
    if (type == "minecraft:cow") return {0.9f, 1.4f};
    if (type == "minecraft:sheep") return {0.9f, 1.3f};
    if (type == "minecraft:chicken") return {0.4f, 0.7f};
    return {0.9f, 0.9f};
}

float maxHealthOf(const string& type) {
    if (type == "minecraft:spider") return 16;
    if (isHostile(type)) return 20;
    if (type == "minecraft:sheep") return 8;
    if (type == "minecraft:chicken") return 4;
    return 10;
}

string soundFor(const string& type, unsigned event) {
    const string name = type.rfind("minecraft:", 0) == 0 ? type.substr(10) : type;
    const string base = "mob." + name + ".";
    if (event == kStep) return base + "step";
    if (name == "zombie" || name == "skeleton")
        return base + (event == kHurt ? "hurt" : event == kDeath ? "death" : "say");
    if (name == "spider") return base + (event == kDeath ? "death" : "say");
    if (name == "creeper") return base + (event == kDeath ? "death" : "say");
    if (event == kDeath && name == "pig") return base + "death";
    // Cows and chickens have their own hurt sound (also used when they die); pigs and sheep reuse their call.
    if ((event == kHurt || event == kDeath) && (name == "cow" || name == "chicken")) return base + "hurt";
    return base + "say";
}

bool damage(Mob& m, float amount) {
    for (const StatusEffect& e : m.effects)                     // Resistance
        if (e.id == 11) amount *= 1.0f - 0.2f * float(e.amp < 4 ? e.amp + 1 : 5);
    if (m.deadTicks > 0 || m.hurtTicks > 0 || !(amount > 0)) return false;
    m.health -= amount;
    m.hurtTicks = 10;
    if (m.health <= 0) {
        m.health = 0;
        m.deadTicks = 20;
        m.panicTicks = m.walkTicks = 0;
        m.events |= kDeath;
    } else {
        if (!isHostile(m.type)) {
            m.panicTicks = 100;
            m.thinkTicks = 1;                               // picks a direction to flee on the next tick
        }
        m.events |= kHurt;
    }
    return true;
}

bool attack(Mob& m, float amount, float fromX, float fromZ, float strength) {
    if (!damage(m, amount)) return false;
    float dx = m.x - fromX, dz = m.z - fromZ;
    float len = sqrtf(dx * dx + dz * dz);
    if (!(len > 0.01f)) { dx = 1; dz = 0; len = 1; }
    dx /= len; dz /= len;
    m.kx = dx * strength;
    m.kz = dz * strength;
    m.vy = 0.36f;
    m.onGround = false;
    if (m.deadTicks == 0) {
        m.targetYaw = atan2f(-dx, dz) * 180.0f / 3.14159265f;   // away from the attacker
        m.thinkTicks = 25;
    }
    return true;
}

vector<uint8_t> eventPacket(int64_t id, uint8_t event) {
    vector<uint8_t> p;
    writeVarInt(p, 27);                                     // EntityEvent (same layout as Survival.cpp)
    writeVarInt64(p, uint64_t(id));
    writeUByte(p, event);
    writeZigZag32(p, 0);                                    // data
    writeUByte(p, 0);                                       // no "fire at position"
    return p;
}

vector<uint8_t> movePacket(const Mob& m) {
    auto angle = [](float deg) {                            // one byte per full turn
        float a = fmodf(deg, 360.0f);
        if (a < 0) a += 360.0f;
        return uint8_t(int(a * 256.0f / 360.0f) & 255);
    };
    vector<uint8_t> p;
    writeVarInt(p, 18);                                     // MoveActorAbsolute (as for falling blocks, Gravity.cpp)
    writeVarInt64(p, uint64_t(m.id));
    writeUByte(p, m.onGround ? 1 : 0);
    writeFloat(p, m.x); writeFloat(p, m.y); writeFloat(p, m.z);
    writeUByte(p, 0); writeUByte(p, angle(m.yaw)); writeUByte(p, angle(m.headYaw));   // pitch, yaw, head yaw
    return p;
}

vector<uint8_t> removePacket(int64_t id) {
    vector<uint8_t> p;
    writeVarInt(p, 14);                                     // RemoveActor
    writeZigZag64(p, id);
    return p;
}

}  // namespace mobs
