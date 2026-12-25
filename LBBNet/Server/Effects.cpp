#include "Effects.h"
#include "Protection.h"
#include "Survival.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GameMode.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/SetEntityDataPacket.h"
#include "../Packets/Multiplayer.h"
#include "../Packets/UpdateAttributesPacket.h"
#include "../World/Mobs.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>

using namespace std;

namespace effects {
namespace {

struct Def { const char* name; uint32_t color; };
const Def kDefs[] = {
    {"", 0}, {"speed", 0x33EBFF}, {"slowness", 0x8BAFE0}, {"haste", 0xD9C043}, {"mining_fatigue", 0x4A4217},
    {"strength", 0xFFC700}, {"instant_health", 0xF82423}, {"instant_damage", 0xA9656A}, {"jump_boost", 0xFDFF84},
    {"nausea", 0x551D4A}, {"regeneration", 0xCD5CAB}, {"resistance", 0x9146F0}, {"fire_resistance", 0xFF9900},
    {"water_breathing", 0x98DAC0}, {"invisibility", 0xF6F6F6}, {"blindness", 0x1F1F23}, {"night_vision", 0xC2FF66},
    {"hunger", 0x587653}, {"weakness", 0x484D48}, {"poison", 0x87A363}, {"wither", 0x736156}, {"health_boost", 0xF87D23},
    {"absorption", 0x2552A5}, {"saturation", 0xF82423}, {"levitation", 0xCEFFFF}, {"fatal_poison", 0x4E9331},
    {"conduit_power", 0x1DC2D1}, {"slow_falling", 0xF3CFB9}, {"bad_omen", 0x0B6138}, {"village_hero", 0x44FF44},
    {"darkness", 0x292721}, {"trial_omen", 0x16A6A6}, {"wind_charged", 0xBDC9FF}, {"weaving", 0x78695A},
    {"oozing", 0x99FFA3}, {"infested", 0x8C9B8C}, {"raid_omen", 0xDE4058}, {"breath_of_the_nautilus", 0x00FFEE},
};
static_assert(sizeof(kDefs) / sizeof(kDefs[0]) == size_t(Last) + 1, "one row per effect id");

constexpr int sec(int s) { return s * 20; }

void send(ClientState& c, const vector<uint8_t>& p) {
    queueGamePacket(c, p);
    flushGamePackets(serverSocket, c.addr, c);
}

// MobEffect (28) to the player itself. event: 1 add, 2 modify, 3 remove.
void announce(ClientState& s, uint8_t event, const StatusEffect& e) {
    if (!s.spawned) return;
    vector<uint8_t> p;
    writeVarInt(p, 28);
    writeVarInt64(p, 1);
    writeUByte(p, event);
    writeZigZag32(p, e.id);
    writeZigZag32(p, e.amp);
    writeBool(p, e.particles);
    writeZigZag32(p, e.ticks < 0 ? -1 : e.ticks);
    writeVarInt64(p, s.lastAuthInputTick);
    writeBool(p, false);                       // ambient
    send(s, p);
}

StatusEffect* findEffect(vector<StatusEffect>& list, int id) {
    for (auto& e : list) if (e.id == id) return &e;
    return nullptr;
}

// Stores it unless what is there is better. 0: nothing changed, 1: new, 2: replaced.
int put(vector<StatusEffect>& list, int id, int amp, int ticks, bool particles) {
    StatusEffect* e = findEffect(list, id);
    if (!e) { list.push_back({id, amp, ticks, particles}); return 1; }
    const bool longer = ticks < 0 || (e->ticks >= 0 && ticks > e->ticks);
    if (amp < e->amp || (amp == e->amp && !longer)) return 0;
    *e = {id, amp, ticks, particles};
    return 2;
}

// Appearance and numbers that follow from the list: invisibility, health boost.
void refresh(ClientState& s) {
    s.vit.maxHealth = maxHealth(s);
    s.vit.health = fminf(s.vit.health, s.vit.maxHealth);
    s.vit.sentHealth = -1.0f;
    if (!s.spawned) return;
    sendSetEntityData(serverSocket, s.addr, s);
    flushGamePackets(serverSocket, s.addr, s);
    broadcastPoseIfChanged(s);
    survival::sendVitals(s);
}

void updateSpeed(ClientState& s) {
    const int fast = level(s, Speed), slow = level(s, Slowness);
    float want = 0.1f;
    if (fast || slow) want = 0.1f * (1.0f + 0.2f * float(fast)) * fmaxf(0.0f, 1.0f - 0.15f * float(slow));
    else if (s.sentSpeed < 0) return;          // never touched: leave the client alone
    if (s.isSprinting) want *= 1.3f;
    if (fabsf(want - s.sentSpeed) < 0.0001f) return;
    s.sentSpeed = fast || slow ? want : -1.0f;
    sendUpdateAttributesSpeed(serverSocket, s.addr, s, want);
    flushGamePackets(serverSocket, s.addr, s);
}

bool undead(const string& type) {
    for (const char* n : {"zombie", "skeleton", "drowned", "husk", "stray", "wither", "phantom", "zoglin", "bogged"})
        if (type.find(n) != string::npos) return true;
    return false;
}

void particles(int dimension, float x, float y, float z, uint32_t color) {
    vector<uint8_t> p;
    writeVarInt(p, 25);                        // LevelEvent
    writeZigZag32(p, 2002);                    // potion splash particles; data = ARGB
    writeFloat(p, x); writeFloat(p, y); writeFloat(p, z);
    writeZigZag32(p, int32_t(0xFF000000u | color));
    forEachClient([&](ClientState& c) { if (c.spawned && c.dimension == dimension) send(c, p); });
}

uint32_t colorOf(uint32_t aux) {
    const auto list = potionEffects(aux);
    return list.empty() ? 0x385DC6u : kDefs[list[0].id].color;
}

ClientState* playerById(int64_t id) {
    ClientState* found = nullptr;
    if (id != 0) forEachClient([&](ClientState& c) { if (c.entityId == id) found = &c; });
    return found;
}

void addToMob(mobs::Mob& m, int id, int amp, int ticks, float instantScale) {
    if (instant(id)) {
        const bool heals = (id == InstantHealth) != undead(m.type);
        const float amount = float((id == InstantHealth ? 4 : 6) << min(amp, 5)) * instantScale;
        if (heals) m.health = fminf(mobs::maxHealthOf(m.type), m.health + amount);
        else { m.hurtTicks = 0; mobs::damage(m, amount); }
        mobs::touch();
        return;
    }
    if (undead(m.type) && (id == Poison || id == Regeneration || id == FatalPoison)) return;
    put(m.effects, id, amp, ticks, true);
}

// A potion reaching a mob. Harm needs the thrower to be allowed to hurt mobs here (lobby protection).
void potionOnMob(int64_t mobId, ClientState* source, uint32_t aux, float durationScale, float instantScale) {
    mobs::Mob* m = mobs::find(mobId);
    if (!m || m->deadTicks > 0) return;
    for (const StatusEffect& e : potionEffects(aux)) {
        const bool hurts = e.id == InstantHealth ? undead(m->type) : e.id == InstantDamage ? !undead(m->type) : harmful(e.id);
        if (hurts && source) {
            if (!protect::guard(*source, protect::Action::HurtMob, m->type)) continue;
            m->provokedBy = source->entityId;
            m->playerHurtTicks = 100;
        }
        addToMob(*m, e.id, e.amp, int(float(e.ticks) * durationScale), instantScale);
    }
}

struct Cloud {
    int dim = 0;
    float x = 0, y = 0, z = 0, radius = 3.0f;
    int age = 0;
    uint32_t aux = 0;
    int64_t owner = 0;
    map<int64_t, int> again;       // entity id -> age from which it is affected again
};
vector<Cloud> g_clouds;
constexpr int kCloudTicks = 600, kCloudWait = 10;
constexpr size_t kMaxClouds = 64;

// True when the cloud is used up.
bool tickCloud(Cloud& c) {
    c.age++;
    c.radius -= 3.0f / float(kCloudTicks);
    if (c.age > kCloudTicks || c.radius <= 0.5f) return true;
    if (c.age % 8 == 1) {
        const float turn = float(c.age) * 0.21f;
        for (int i = 0; i < 4; i++) {
            const float a = turn + float(i) * 1.5708f;
            particles(c.dim, c.x + cosf(a) * c.radius * 0.7f, c.y, c.z + sinf(a) * c.radius * 0.7f, colorOf(c.aux));
        }
    }
    if (c.age < kCloudWait || c.age % 5 != 0) return false;
    ClientState* owner = playerById(c.owner);
    const auto inside = [&](float x, float feet, float z) {
        const float dx = x - c.x, dz = z - c.z;
        return dx * dx + dz * dz <= c.radius * c.radius && feet < c.y + 0.5f && feet + 1.8f > c.y;
    };
    const auto ready = [&](int64_t id) {
        auto it = c.again.find(id);
        if (it != c.again.end() && c.age < it->second) return false;
        c.again[id] = c.age + 40;
        c.radius -= 0.5f;
        return true;
    };
    vector<ClientState*> players;
    forEachClient([&](ClientState& p) {
        if (p.spawned && !p.vit.dead && p.dimension == c.dim && p.gameMode != gm::Spectator && inside(p.posX, p.posY - 1.62f, p.posZ))
            players.push_back(&p);
    });
    for (ClientState* p : players)
        if (ready(p->entityId)) applyPotion(*p, owner, c.aux, 0.25f, 0.5f);
    vector<int64_t> touched;
    for (const auto& [id, m] : mobs::all())
        if (m.dimension == c.dim && inside(m.x, m.y, m.z)) touched.push_back(id);
    for (int64_t id : touched)
        if (ready(id)) potionOnMob(id, owner, c.aux, 0.25f, 0.5f);
    return false;
}

// Damage over time, the same rhythm for players and mobs.
bool due(int ticksLeft, int base, int amp) {
    const int every = max(1, base >> min(amp, 8));
    return abs(ticksLeft) % every == 0;
}

}  // namespace

const char* name(int id) { return id > 0 && id <= Last ? kDefs[id].name : ""; }

int idByName(const string& text) {
    string n = text.rfind("minecraft:", 0) == 0 ? text.substr(10) : text;
    for (char& c : n) c = char(tolower(static_cast<unsigned char>(c)));
    for (int i = 1; i <= Last; i++) if (n == kDefs[i].name) return i;
    char* end = nullptr;
    const long v = strtol(n.c_str(), &end, 10);
    return !n.empty() && *end == 0 && v > 0 && v <= Last ? int(v) : 0;
}

bool instant(int id) { return id == InstantHealth || id == InstantDamage; }

bool harmful(int id) {
    switch (id) {
        case Slowness: case MiningFatigue: case InstantDamage: case Nausea: case Blindness: case Hunger: case Weakness:
        case Poison: case Wither: case Levitation: case FatalPoison: case Darkness: case WindCharged: case Weaving:
        case Oozing: case Infested: return true;
        default: return false;
    }
}

vector<StatusEffect> potionEffects(uint32_t aux) {
    struct Row { uint32_t aux; int id, amp, ticks; };
    static const Row kRows[] = {
        {5, NightVision, 0, sec(180)}, {6, NightVision, 0, sec(480)}, {7, Invisibility, 0, sec(180)}, {8, Invisibility, 0, sec(480)},
        {9, JumpBoost, 0, sec(180)}, {10, JumpBoost, 0, sec(480)}, {11, JumpBoost, 1, sec(90)},
        {12, FireResistance, 0, sec(180)}, {13, FireResistance, 0, sec(480)},
        {14, Speed, 0, sec(180)}, {15, Speed, 0, sec(480)}, {16, Speed, 1, sec(90)},
        {17, Slowness, 0, sec(90)}, {18, Slowness, 0, sec(240)}, {19, WaterBreathing, 0, sec(180)}, {20, WaterBreathing, 0, sec(480)},
        {21, InstantHealth, 0, 1}, {22, InstantHealth, 1, 1}, {23, InstantDamage, 0, 1}, {24, InstantDamage, 1, 1},
        {25, Poison, 0, sec(45)}, {26, Poison, 0, sec(120)}, {27, Poison, 1, sec(22)},
        {28, Regeneration, 0, sec(45)}, {29, Regeneration, 0, sec(120)}, {30, Regeneration, 1, sec(22)},
        {31, Strength, 0, sec(180)}, {32, Strength, 0, sec(480)}, {33, Strength, 1, sec(90)},
        {34, Weakness, 0, sec(90)}, {35, Weakness, 0, sec(240)}, {36, Wither, 1, sec(40)},
        {37, Slowness, 3, sec(20)}, {37, Resistance, 2, sec(20)}, {38, Slowness, 3, sec(40)}, {38, Resistance, 2, sec(40)},
        {39, Slowness, 5, sec(20)}, {39, Resistance, 3, sec(20)},
        {40, SlowFalling, 0, sec(90)}, {41, SlowFalling, 0, sec(240)}, {42, Slowness, 3, sec(20)},
        {43, WindCharged, 0, sec(180)}, {44, Weaving, 0, sec(180)}, {45, Oozing, 0, sec(180)}, {46, Infested, 0, sec(180)},
    };
    vector<StatusEffect> out;
    for (const Row& r : kRows) if (r.aux == aux) out.push_back({r.id, r.amp, r.ticks, true});
    if (out.empty() && aux > 4) {
        static set<uint32_t> logged;
        if (logged.size() < 50 && logged.insert(aux).second) cout << "[Effects] potion " << aux << " is unknown: no effect\n";
    }
    return out;
}

int level(const vector<StatusEffect>& list, int id) {
    for (const auto& e : list) if (e.id == id) return e.amp + 1;
    return 0;
}
int level(const ClientState& s, int id) { return level(s.effects, id); }

float maxHealth(const ClientState& s) { return 20.0f + 4.0f * float(level(s, HealthBoost)); }

float meleeDamage(const vector<StatusEffect>& list, float base) {
    if (const int n = level(list, Strength)) { const float k = powf(1.3f, float(n)); base = base * k + (k - 1.0f) / 0.3f; }
    if (const int n = level(list, Weakness)) { const float k = powf(0.8f, float(n)); base = base * k + (k - 1.0f) / 0.4f; }
    return fmaxf(0.0f, base);
}

void add(ClientState& s, int id, int amp, int ticks, bool shown, ClientState* source, float instantScale) {
    if (id <= 0 || id > Last) { cout << "[Effects] unknown effect id " << id << "\n"; return; }
    if (s.vit.dead) return;
    amp = max(0, min(amp, 255));
    if (instant(id)) {
        const float amount = float((id == InstantHealth ? 4 : 6) << min(amp, 5)) * instantScale;
        if (id == InstantHealth) { survival::heal(s, amount); survival::sendVitals(s); }
        else survival::hurt(s, survival::Cause::Magic, amount, source != &s ? source : nullptr);
        return;
    }
    if (ticks == 0) return;
    const int what = put(s.effects, id, amp, ticks, shown);
    if (!what) return;
    if (id == Absorption) { s.absorption = 4.0f * float(amp + 1); s.vit.sentHealth = -1.0f; }
    announce(s, what == 1 ? 1 : 2, *findEffect(s.effects, id));
    refresh(s);
    updateSpeed(s);
}

bool remove(ClientState& s, int id) {
    StatusEffect* e = findEffect(s.effects, id);
    if (!e) return false;
    const StatusEffect gone = *e;
    s.effects.erase(s.effects.begin() + (e - s.effects.data()));
    if (id == Absorption) s.absorption = 0;
    announce(s, 3, gone);
    refresh(s);
    updateSpeed(s);
    return true;
}

void clear(ClientState& s) {
    while (!s.effects.empty()) remove(s, s.effects.back().id);
}

bool allowedOn(const ClientState& target, const ClientState* source, int id) {
    if (target.gameMode == gm::Spectator) return false;
    const bool hurts = harmful(id);
    if (!hurts) return true;
    if (!survival::canTakeDamage(target)) return false;
    return !source || source == &target || survival::pvpEnabled();
}

void applyPotion(ClientState& target, ClientState* source, uint32_t aux, float durationScale, float instantScale) {
    if (aux == 0) target.vit.fireTicks = 0;            // water puts a player out
    for (const StatusEffect& e : potionEffects(aux)) {
        if (!allowedOn(target, source, e.id)) continue;
        add(target, e.id, e.amp, max(1, int(float(e.ticks) * durationScale)), true, source, instantScale);
    }
}

void consumed(ClientState& s, const string& itemName) {
    const string n = itemName.rfind("minecraft:", 0) == 0 ? itemName.substr(10) : itemName;
    const auto chance = [](int percent) { return rand() % 100 < percent; };
    const auto give = [&](int id, int amp, int seconds) { if (allowedOn(s, &s, id)) add(s, id, amp, sec(seconds)); };
    if (n == "milk_bucket") clear(s);
    else if (n == "honey_bottle") remove(s, Poison);
    else if (n == "golden_apple") { give(Regeneration, 1, 5); give(Absorption, 0, 120); }
    else if (n == "enchanted_golden_apple") {
        give(Regeneration, 1, 30); give(Absorption, 3, 120); give(Resistance, 0, 300); give(FireResistance, 0, 300);
    }
    else if (n == "spider_eye") give(Poison, 0, 5);
    else if (n == "poisonous_potato") { if (chance(60)) give(Poison, 0, 5); }
    else if (n == "rotten_flesh") { if (chance(80)) give(Hunger, 0, 30); }
    else if (n == "chicken") { if (chance(30)) give(Hunger, 0, 30); }
    else if (n == "pufferfish") { give(Poison, 1, 60); give(Hunger, 2, 15); give(Nausea, 0, 15); }
}

void splash(int dimension, float x, float y, float z, uint32_t aux, int64_t ownerEntityId, ClientState* direct) {
    DimensionScope scope(dimension);
    ClientState* owner = playerById(ownerEntityId);
    playSoundAt("random.glass", x, y, z, 1.0f, 1.0f);
    particles(dimension, x, y, z, colorOf(aux));
    vector<pair<ClientState*, float>> players;
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.vit.dead || c.dimension != dimension || c.gameMode == gm::Spectator) return;
        const float dx = c.posX - x, dy = (c.posY - 0.72f) - y, dz = c.posZ - z;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (&c == direct) players.push_back({&c, 1.0f});
        else if (d < 4.0f) players.push_back({&c, 1.0f - d / 4.0f});
    });
    for (auto& [c, k] : players) applyPotion(*c, owner, aux, k, k);
    vector<pair<int64_t, float>> inRange;
    for (const auto& [id, m] : mobs::all()) {
        if (m.dimension != dimension) continue;
        const float dx = m.x - x, dy = m.y + 0.9f - y, dz = m.z - z;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d < 4.0f) inRange.push_back({id, 1.0f - d / 4.0f});
    }
    for (auto& [id, k] : inRange) potionOnMob(id, owner, aux, k, k);
}

void cloud(int dimension, float x, float y, float z, uint32_t aux, int64_t ownerEntityId) {
    DimensionScope scope(dimension);
    playSoundAt("random.glass", x, y, z, 1.0f, 1.0f);
    particles(dimension, x, y, z, colorOf(aux));
    if (g_clouds.size() >= kMaxClouds) g_clouds.erase(g_clouds.begin());
    Cloud c;
    c.dim = dimension; c.x = x; c.y = y; c.z = z; c.aux = aux; c.owner = ownerEntityId;
    g_clouds.push_back(std::move(c));
}

size_t cloudCount() { return g_clouds.size(); }

void tick(ClientState& s) {
    if (!s.spawned || s.vit.dead) return;
    if (!s.effectsSynced) {                          // after joining or changing dimension
        s.effectsSynced = true;
        for (const auto& e : s.effects) announce(s, 1, e);
        if (!s.effects.empty()) { s.sentSpeed = -1.0f; refresh(s); }
    }
    vector<int> over;
    for (size_t i = 0; i < s.effects.size(); i++) {
        const StatusEffect e = s.effects[i];
        const int left = e.ticks;
        switch (e.id) {
            case Regeneration: if (due(left, 50, e.amp)) { survival::heal(s, 1.0f); survival::sendVitals(s); } break;
            case Poison:
                if (due(left, 25, e.amp) && s.vit.health > 1.0f) survival::hurt(s, survival::Cause::Magic, fminf(1.0f, s.vit.health - 1.0f));
                break;
            case FatalPoison: if (due(left, 25, e.amp)) survival::hurt(s, survival::Cause::Magic, 1.0f); break;
            case Wither: if (due(left, 40, e.amp)) survival::hurt(s, survival::Cause::Wither, 1.0f); break;
            case Hunger: if (survival::canTakeDamage(s)) s.vit.exhaustion = fminf(40.0f, s.vit.exhaustion + 0.005f * float(e.amp + 1)); break;
            case Saturation:
                s.vit.food = min(20, s.vit.food + e.amp + 1);
                s.vit.saturation = fminf(float(s.vit.food), s.vit.saturation + float(2 * (e.amp + 1)));
                survival::sendVitals(s);
                break;
            default: break;
        }
        if (s.vit.dead) return;                      // died of it: the list is gone
        if (i >= s.effects.size() || s.effects[i].id != e.id) break;
        if (s.effects[i].ticks > 0 && --s.effects[i].ticks == 0) over.push_back(e.id);
    }
    for (int id : over) remove(s, id);
    updateSpeed(s);
}

void tickWorld() {
    for (size_t i = 0; i < g_clouds.size();) {
        DimensionScope scope(g_clouds[i].dim);
        Cloud c = g_clouds[i];
        if (tickCloud(c)) g_clouds.erase(g_clouds.begin() + long(i));
        else { g_clouds[i] = std::move(c); i++; }
    }
    vector<int64_t> ids;
    for (const auto& [id, m] : mobs::all()) if (!m.effects.empty()) ids.push_back(id);
    for (int64_t id : ids) {
        mobs::Mob* m = mobs::find(id);
        if (!m || m->deadTicks > 0) continue;
        for (StatusEffect& e : m->effects) {
            if (e.id == Regeneration && due(e.ticks, 50, e.amp)) m->health = fminf(mobs::maxHealthOf(m->type), m->health + 1.0f);
            if (((e.id == Poison && m->health > 1.0f && due(e.ticks, 25, e.amp)) || (e.id == FatalPoison && due(e.ticks, 25, e.amp)) ||
                 (e.id == Wither && due(e.ticks, 40, e.amp)))) { m->hurtTicks = 0; mobs::damage(*m, 1.0f); mobs::touch(); }
            if (e.ticks > 0) e.ticks--;
        }
        m->effects.erase(remove_if(m->effects.begin(), m->effects.end(), [](const StatusEffect& e) { return e.ticks == 0; }), m->effects.end());
    }
}

}  // namespace effects
