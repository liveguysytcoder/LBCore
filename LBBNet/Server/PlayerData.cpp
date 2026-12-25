#include "Experience.h"
#include "PlayerData.h"
#include "FileUtil.h"
#include "../Packets/GameMode.h"
#include "../Packets/ItemLookup.h"
#include "../Packets/ItemStackIO.h"
#include "../../Config/Config.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace std;

namespace {

string g_dir;  // worlds/<level>/players
const uint8_t kMagic[4] = {'L', 'B', 'P', 'D'};
const uint16_t kVersion = 1;

// ---- tiny binary writer / bounds-checked reader (little endian) ----
struct Writer {
    vector<uint8_t> b;
    void u8(uint8_t v) { b.push_back(v); }
    void u16(uint16_t v) { u8(v & 0xFF); u8(v >> 8); }
    void u32(uint32_t v) { for (int i = 0; i < 4; i++) u8((v >> (8 * i)) & 0xFF); }
    void i32(int32_t v) { u32((uint32_t)v); }
    void f32(float v) { uint32_t x; memcpy(&x, &v, 4); u32(x); }
    void str(const string& s) { u16((uint16_t)min<size_t>(s.size(), 65535)); b.insert(b.end(), s.begin(), s.begin() + min<size_t>(s.size(), 65535)); }
    void bytes(const string& s) { u32((uint32_t)s.size()); b.insert(b.end(), s.begin(), s.end()); }
};

struct Reader {
    const vector<uint8_t>& b;
    size_t p = 0;
    explicit Reader(const vector<uint8_t>& buf) : b(buf) {}
    void need(size_t n) { if (p + n > b.size()) throw runtime_error("truncated"); }
    uint8_t u8() { need(1); return b[p++]; }
    uint16_t u16() { uint16_t lo = u8(); return (uint16_t)(lo | (u8() << 8)); }
    uint32_t u32() { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)u8() << (8 * i); return v; }
    int32_t i32() { return (int32_t)u32(); }
    float f32() { uint32_t x = u32(); float v; memcpy(&v, &x, 4); return v; }
    string str() { size_t n = u16(); need(n); string s(b.begin() + p, b.begin() + p + n); p += n; return s; }
    string bytes() { size_t n = u32(); if (n > 1u << 20) throw runtime_error("item data too large"); need(n); string s(b.begin() + p, b.begin() + p + n); p += n; return s; }
};

string sanitize(const string& in) {
    string out;
    for (unsigned char c : in) {
        if (isalnum(c) || c == '-' || c == '_') out += (char)c;
        else if (c == ' ') out += '_';
    }
    return out;
}

// "" = this player cannot be saved (no usable identity at all).
string playerKey(const ClientState& s) {
    string k = sanitize(s.xuid);
    if (!k.empty()) return k;
    k = sanitize(s.identityUUID);
    if (!k.empty()) return "uuid_" + k;
    k = sanitize(s.displayName);
    if (!k.empty()) { for (auto& c : k) c = (char)tolower((unsigned char)c); return "name_" + k; }
    return "";
}

string pathFor(const ClientState& s) {
    string k = playerKey(s);
    return k.empty() ? "" : g_dir + "/" + k + ".dat";
}

void writeSlot(Writer& w, const ClientState::ItemStackSlot& it) {
    if (it.count == 0 || it.name.empty()) { w.u8(0); return; }
    w.u8(1);
    w.str(it.name);
    w.u16(it.count);
    w.u32(it.aux);
    w.i32(it.blockRuntimeId);
    w.bytes(it.nbt);
}

// Returns an empty slot for items this game version does not know any more.
ClientState::ItemStackSlot readSlot(Reader& r) {
    ClientState::ItemStackSlot it;
    if (r.u8() == 0) return it;
    string name = r.str();
    uint16_t count = r.u16();
    uint32_t aux = r.u32();
    int32_t hash = r.i32();
    string nbt = r.bytes();
    if (name.empty() || itemIdForName(name) == 0 || count == 0) return it;   // stale item: drop it
    uint16_t cap = maxStackSize(name);
    it.name = name;
    it.count = count > cap ? cap : count;
    it.aux = aux;
    it.blockRuntimeId = hash;
    it.nbt = nbt;
    return it;
}

bool readFile(const string& path, vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return true;
}

void assignStackIds(ClientState& s) {
    auto id = [&](ClientState::ItemStackSlot& it) { it.stackNetworkId = it.count ? s.nextStackNetworkId++ : 0; };
    for (auto& it : s.mainInventory) id(it);
    for (auto& it : s.armorItems) id(it);
    id(s.offhandItem);
}

}  // namespace

void initPlayerData(const string& worldPath) {
    g_dir = worldPath + "/players";
    makeDirs(g_dir);  // creates worldPath too
    cout << "[PlayerData] Saving players to " << g_dir << "\n";
}

void loadPlayerData(ClientState& s) {
    s.gameMode = gm::defaultMode();
    s.hasSavedPosition = false;
    s.dimension = kOverworld;
    s.hasReturn = false;
    s.vit = ClientState::Vitals();
    s.effects.clear();
    s.absorption = 0;
    s.effectsSynced = false;
    const string path = pathFor(s);

    vector<uint8_t> raw;
    if (!path.empty() && readFile(path, raw)) {
        try {
            Reader r(raw);
            for (int i = 0; i < 4; i++) if (r.u8() != kMagic[i]) throw runtime_error("bad magic");
            uint16_t version = r.u16();
            if (version != kVersion) throw runtime_error("unsupported version " + to_string(version));

            int32_t mode = r.i32();
            uint8_t hotbar = r.u8();
            bool hasPos = r.u8() != 0;
            float px = r.f32(), py = r.f32(), pz = r.f32(), yaw = r.f32(), pitch = r.f32();

            array<ClientState::ItemStackSlot, 36> inv;
            for (auto& it : inv) it = readSlot(r);
            ClientState::ItemStackSlot off = readSlot(r);
            array<ClientState::ItemStackSlot, 4> armor;
            for (auto& it : armor) it = readSlot(r);

            int dimension = kOverworld;
            bool hasReturn = false;
            float rx = 0, ry = 0, rz = 0;
            try {
                dimension = validDimension(r.u8());
                hasReturn = r.u8() != 0;
                rx = r.f32(); ry = r.f32(); rz = r.f32();
            } catch (const exception&) {
                dimension = kOverworld;   // an older file
                hasReturn = false;
            }

            float health = 20.0f, saturation = 5.0f;
            int food = 20;
            bool wasDead = false;
            try {
                health = r.f32();
                food = r.u8();
                saturation = r.f32();
                wasDead = r.u8() != 0;
            } catch (const exception&) {
                health = 20.0f; food = 20; saturation = 5.0f; wasDead = false;   // an older file
            }

            int32_t xpLevel = 0, xpPoints = 0;
            try { xpLevel = r.i32(); xpPoints = r.i32(); } catch (const exception&) { xpLevel = 0; xpPoints = 0; }   // an older file: no XP yet

            vector<StatusEffect> active;
            float absorption = 0;
            try {
                const int n = r.u8();
                for (int i = 0; i < n; i++) {
                    StatusEffect e;
                    e.id = r.u8(); e.amp = r.u8(); e.ticks = r.i32(); e.particles = r.u8() != 0;
                    if (e.id > 0 && e.id <= 37 && e.ticks != 0) active.push_back(e);
                }
                absorption = r.f32();
            } catch (const exception&) { active.clear(); absorption = 0; }   // an older file

            // Everything decoded: only now touch the live state.
            if (!wasDead) { s.effects = active; s.absorption = isfinite(absorption) && absorption > 0 ? absorption : 0; }
            s.xpLevel = xpLevel; s.xpPoints = xpPoints;
            experience::sanitize(s);
            if (gm::isValid(mode) && !getConfig().forceGamemode) s.gameMode = mode;
            s.selectedHotbarSlot = hotbar < 9 ? hotbar : 0;
            s.mainInventory = inv;
            s.offhandItem = off;
            s.armorItems = armor;
            assignStackIds(s);
            if (hasPos && isfinite(px) && isfinite(py) && isfinite(pz) &&
                py > -64.0f && py < 400.0f && fabsf(px) < 3.0e7f && fabsf(pz) < 3.0e7f) {
                s.hasSavedPosition = true;
                s.savedX = px; s.savedY = py; s.savedZ = pz;
                s.savedYaw = yaw; s.savedPitch = pitch;
                s.dimension = dimension;   // only together with the position that belongs to it
            }
            if (hasReturn && isfinite(rx) && isfinite(ry) && isfinite(rz)) {
                s.hasReturn = true;
                s.returnX = rx; s.returnY = ry; s.returnZ = rz;
            }
            if (wasDead) {          // left on the death screen: comes back alive at the world spawn
                s.hasSavedPosition = false;
                s.dimension = kOverworld;
                s.hasReturn = false;
            } else if (isfinite(health) && health > 0.0f && health <= 20.0f && food >= 0 && food <= 20 && isfinite(saturation)) {
                s.vit.health = health;
                s.vit.food = food;
                s.vit.saturation = saturation < 0 ? 0 : (saturation > 20 ? 20 : saturation);
            }
            cout << "[PlayerData] Loaded " << path << " (" << gm::name(s.gameMode) << ")\n";
        } catch (const exception& e) {
            cout << "[PlayerData] " << path << " is unreadable (" << e.what() << ") - moved to .bad, starting fresh\n";
            replaceFile(path, path + ".bad");
            s.mainInventory = {};
            s.armorItems = {};
            s.offhandItem = {};
            s.gameMode = gm::defaultMode();
        }
    } else if (!path.empty()) {
        cout << "[PlayerData] New player " << s.displayName << " (" << gm::name(s.gameMode) << ")\n";
    }
    s.playerDataLoaded = true;
}

void savePlayerData(const ClientState& s) {
    if (!s.playerDataLoaded || !s.spawned) return;
    const string path = pathFor(s);
    if (path.empty() || g_dir.empty()) return;

    Writer w;
    for (uint8_t m : kMagic) w.u8(m);
    w.u16(kVersion);
    w.i32(s.gameMode);
    w.u8(s.selectedHotbarSlot);
    // Eye position. Before the first PlayerAuthInput the live fields are still zero,
    // so keep whatever was restored instead.
    if (s.receivedAuthInput) {
        w.u8(1); w.f32(s.posX); w.f32(s.posY); w.f32(s.posZ); w.f32(s.yaw); w.f32(s.pitch);
    } else if (s.hasSavedPosition) {
        w.u8(1); w.f32(s.savedX); w.f32(s.savedY); w.f32(s.savedZ); w.f32(s.savedYaw); w.f32(s.savedPitch);
    } else {
        w.u8(0); for (int i = 0; i < 5; i++) w.f32(0.0f);
    }
    for (const auto& it : s.mainInventory) writeSlot(w, it);
    writeSlot(w, s.offhandItem);
    for (const auto& it : s.armorItems) writeSlot(w, it);
    // Appended later, so files from before dimensions simply end here.
    w.u8(uint8_t(s.dimension));
    w.u8(s.hasReturn ? 1 : 0);
    w.f32(s.returnX); w.f32(s.returnY); w.f32(s.returnZ);
    w.f32(s.vit.health); w.u8(uint8_t(s.vit.food)); w.f32(s.vit.saturation); w.u8(s.vit.dead ? 1 : 0);
    w.i32(s.xpLevel); w.i32(s.xpPoints);          // experience (appended after health: older files simply end before it)
    // Status effects (appended after experience).
    w.u8(uint8_t(min<size_t>(s.effects.size(), 64)));
    for (size_t i = 0; i < s.effects.size() && i < 64; i++) {
        w.u8(uint8_t(s.effects[i].id)); w.u8(uint8_t(s.effects[i].amp)); w.i32(s.effects[i].ticks); w.u8(s.effects[i].particles);
    }
    w.f32(s.absorption);

    const string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { cout << "[PlayerData] WARNING: cannot write " << tmp << "\n"; return; }
    bool ok = fwrite(w.b.data(), 1, w.b.size(), f) == w.b.size();
    ok = (fclose(f) == 0) && ok;
    if (!ok || !replaceFile(tmp, path)) {
        cout << "[PlayerData] WARNING: could not save " << path << "\n";
        removeFile(tmp);
    }
}

void saveAllPlayers() {
    int n = 0;
    forEachClient([&](ClientState& c) { if (c.playerDataLoaded && c.spawned) { savePlayerData(c); n++; } });
    if (n) cout << "[PlayerData] Saved " << n << " player(s)\n";
}
