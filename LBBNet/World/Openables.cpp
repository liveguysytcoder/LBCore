#include "Openables.h"
#include "BlockUpgrade.h"
#include "Dimension.h"
#include "WorldEdits.h"
#include "WorldState.h"
#include "ItemEntities.h"
#include "../Packets/BlockDrops.h"
#include "../Packets/BlockHash.h"
#include "../Packets/BlockPlacement.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../Server/FileUtil.h"
#include "../../LBNet/Server/Clients.h"
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <tuple>

using namespace std;

namespace openables {
namespace {

constexpr int kStoneButtonTicks = 20;
constexpr int kWoodButtonTicks = 30;
constexpr float kTrapdoorThickness = 0.1875f;          // 3/16
constexpr float kShutGateHeight = 1.5f;
constexpr float kLeverOnPitch = 0.6f, kLeverOffPitch = 0.5f;
constexpr float kPressPitch = 0.6f, kReleasePitch = 0.5f;
constexpr float kDoorPitchLow = 0.9f, kDoorPitchHigh = 1.0f;
constexpr int kSaveEveryTicks = 200;                   // at most one write of the timers per 10 s of game time

const char* const kCardinal[] = {"south", "west", "north", "east"};     // indices as lookCardinal()

struct Release { string name; int ticks; };
map<tuple<int32_t, int32_t, int32_t>, Release> g_releases[kDimensionCount];
string g_stateDir;
bool g_changed = false;
int g_sinceSave = kSaveEveryTicks;

bool endsWith(const string& s, const char* suffix) {        // no allocation: collision asks for every block
    const size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}
bool contains(const string& s, const char* part) { return s.find(part) != string::npos; }

void logUnknown(const string& name, int32_t hash) {
    static set<int32_t> seen;
    if (seen.size() < 1000 && seen.insert(hash).second)
        cout << "[Openables] unknown block state for " << name << " (" << hash << "); left as it is and treated as solid\n";
}

// The block's states, only if it has every key this file reads for its kind.
bool decode(const string& name, int32_t hash, BlockDesc& b) {
    const Kind kind = kindOf(name);
    bool ok = decodeBlockHash(name, hash, b);
    const auto has = [&](const char* key) { return b.states.count(key) > 0; };
    if (ok) {
        if (kind == Kind::Door) ok = has("open_bit") && has("upper_block_bit") && has("door_hinge_bit") && has("minecraft:cardinal_direction");
        else if (kind == Kind::Trapdoor) ok = has("open_bit") && has("upside_down_bit");
        else if (kind == Kind::Gate) ok = has("open_bit") && has("minecraft:cardinal_direction");
        else if (kind == Kind::Lever) ok = has("open_bit");
        else if (kind == Kind::Button) ok = has("button_pressed_bit");
        else ok = false;
    }
    if (!ok) logUnknown(name, hash);
    return ok;
}
bool decodeAt(int32_t x, int32_t y, int32_t z, BlockDesc& b) { return decode(trueBlockAt(x, y, z), trueBlockHashAt(x, y, z), b); }

// The other half of the door `b` at x,y,z: same door, the opposite half.
bool partnerOf(const BlockDesc& b, int32_t x, int32_t y, int32_t z, int32_t& otherY, BlockDesc& other) {
    const bool upper = b.states.at("upper_block_bit").i != 0;
    otherY = upper ? y - 1 : y + 1;
    if (otherY < dimensionMinY() || otherY > dimensionMaxY() || trueBlockAt(x, otherY, z) != b.name) return false;
    return decodeAt(x, otherY, z, other) && (other.states.at("upper_block_bit").i != 0) != upper;
}

// Writes a changed state of the same block and tells everybody.
void write(const BlockDesc& b, int32_t x, int32_t y, int32_t z) {
    const int32_t hash = blockDescHash(b);
    {
        KeepBlockEntity keep;
        recordBlockEdit(x, y, z, b.name, hash);
    }
    broadcastUpdateBlock(x, y, z, hash);
}

void sound(const string& name, int32_t x, int32_t y, int32_t z, float pitch) {
    playSoundAt(name, float(x) + 0.5f, float(y) + 0.5f, float(z) + 0.5f, 1.0f, pitch);
}

float doorPitch() {
    static mt19937 rng{random_device{}()};
    return uniform_real_distribution<float>(kDoorPitchLow, kDoorPitchHigh)(rng);
}

int buttonTicks(const string& name) {
    return name == "minecraft:stone_button" || name == "minecraft:polished_blackstone_button" ? kStoneButtonTicks
                                                                                              : kWoodButtonTicks;
}

void schedule(const string& name, int32_t x, int32_t y, int32_t z) {
    g_releases[currentDimension()][make_tuple(x, y, z)] = {name, buttonTicks(name)};
    g_changed = true;
}

// The time is up: release it, if it is still the same pressed button.
void release(const string& name, int32_t x, int32_t y, int32_t z) {
    if (trueBlockAt(x, y, z) != name) return;
    BlockDesc b;
    if (!decodeAt(x, y, z, b) || !b.states["button_pressed_bit"].i) return;
    b.states["button_pressed_bit"].i = 0;
    write(b, x, y, z);
    sound(soundName(name, false), x, y, z, kReleasePitch);
}

}  // namespace

Kind kindOf(const string& name) {
    if (name == "minecraft:trapdoor" || endsWith(name, "_trapdoor")) return Kind::Trapdoor;
    if (endsWith(name, "_door")) return Kind::Door;
    if (name == "minecraft:fence_gate" || endsWith(name, "_fence_gate")) return Kind::Gate;
    if (name == "minecraft:lever") return Kind::Lever;
    if (endsWith(name, "_button")) return Kind::Button;
    return Kind::None;
}

bool handOperable(const string& name) {
    return kindOf(name) != Kind::None && name != "minecraft:iron_door" && name != "minecraft:iron_trapdoor";
}

bool doorOpenAt(int32_t x, int32_t y, int32_t z, bool& open) {
    BlockDesc b;
    if (kindOf(trueBlockAt(x, y, z)) != Kind::Door || !decodeAt(x, y, z, b)) return false;
    int32_t otherY;
    BlockDesc other;
    const bool lowerElsewhere = b.states["upper_block_bit"].i && partnerOf(b, x, y, z, otherY, other);
    open = (lowerElsewhere ? other : b).states["open_bit"].i != 0;
    return true;
}

bool otherHalf(int32_t x, int32_t y, int32_t z, int32_t& otherY) {
    BlockDesc b, other;
    return kindOf(trueBlockAt(x, y, z)) == Kind::Door && decodeAt(x, y, z, b) && partnerOf(b, x, y, z, otherY, other);
}

int32_t placedDoorHash(const string& name, int look, bool hingeRight, bool upper) {
    // A Bedrock door's cardinal direction is the player's facing turned clockwise.
    return computeBlockHash(name, {{"door_hinge_bit", BlockStateValue::ofByte(hingeRight)},
                                   {"minecraft:cardinal_direction", BlockStateValue::ofString(kCardinal[(look + 1) & 3])},
                                   {"open_bit", BlockStateValue::ofByte(0)},
                                   {"upper_block_bit", BlockStateValue::ofByte(upper)}});
}

bool isOpenTrapdoor(int32_t x, int32_t y, int32_t z) {
    const string name = trueBlockAt(x, y, z);
    BlockDesc b;
    return kindOf(name) == Kind::Trapdoor && decodeAt(x, y, z, b) && b.states["open_bit"].i != 0;
}

void dropUnsupported(int32_t x, int32_t y, int32_t z) {
    if (!blockIsReplaceable(trueBlockAt(x, y, z))) return;
    static const int step[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
    for (const auto& d : step) {
        const int32_t ax = x + d[0], ay = y + d[1], az = z + d[2];
        if (ay < dimensionMinY() || ay > dimensionMaxY()) continue;
        const string name = trueBlockAt(ax, ay, az);
        const Kind kind = kindOf(name);
        BlockDesc b;
        if ((kind != Kind::Lever && kind != Kind::Button) || !decodeAt(ax, ay, az, b)) continue;
        // The direction the block points, away from its support.
        int face = -1;
        if (kind == Kind::Button && b.states.count("facing_direction")) face = int(b.states["facing_direction"].i);
        else if (kind == Kind::Lever && b.states.count("lever_direction")) {
            const string& way = b.states["lever_direction"].s;
            face = way.rfind("down", 0) == 0 ? 0 : way.rfind("up", 0) == 0 ? 1
                   : way == "north" ? 2 : way == "south" ? 3 : way == "west" ? 4 : way == "east" ? 5 : -1;
        }
        // step[face] leads from the support to the attached block.
        if (face < 0 || face > 5 || d[0] != step[face][0] || d[1] != step[face][1] || d[2] != step[face][2]) continue;
        const int32_t hash = trueBlockHashAt(ax, ay, az);
        recordBlockEdit(ax, ay, az, "minecraft:air");
        broadcastUpdateBlock(ax, ay, az, computeBlockHash("minecraft:air", {}));
        vector<BlockDrop> drops;
        blockDrops(name, hash, drops, nullptr);
        for (const BlockDrop& drop : drops) {
            ResolvedItem item;
            if (!resolveItemName(drop.item, 0, item)) continue;
            ClientState::ItemStackSlot stack;
            stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
            stack.nbt = item.nbt; stack.count = uint16_t(drop.count);
            spawnBlockDrop(stack, ax, ay, az);
        }
    }
}

float collisionTop(const string& name, int32_t hash) {
    BlockDesc b;
    if (!decode(name, hash, b)) return 1.0f;
    const Kind kind = kindOf(name);
    const bool open = b.states["open_bit"].i != 0;
    if (open) return 0.0f;
    if (kind == Kind::Gate) return kShutGateHeight;
    if (kind == Kind::Trapdoor && !b.states["upside_down_bit"].i) return kTrapdoorThickness;
    return 1.0f;
}

float doorTopAt(int32_t x, int32_t y, int32_t z) {
    bool open = false;
    return doorOpenAt(x, y, z, open) && open ? 0.0f : 1.0f;
}

string soundName(const string& name, bool on) {
    const Kind kind = kindOf(name);
    if (kind == Kind::Lever) return "random.lever_click";
    const char* wood = contains(name, "crimson") || contains(name, "warped") ? "nether_wood"
                     : contains(name, "cherry") ? "cherry_wood"
                     : contains(name, "bamboo") ? "bamboo_wood" : nullptr;
    if (kind == Kind::Button) {
        if (wood) return string(on ? "click_on." : "click_off.") + wood + "_button";
        return buttonTicks(name) == kStoneButtonTicks ? "random.stone_click" : "random.wood_click";
    }
    const string verb = on ? "open" : "close";
    if (kind == Kind::Gate) return verb + (wood ? string(".") + wood + "_fence_gate" : string(".fence_gate"));
    const char* what = kind == Kind::Trapdoor ? "trapdoor" : "door";
    if (contains(name, "copper")) return verb + "_" + what + ".copper";
    return verb + "." + (wood ? wood : "wooden") + "_" + what;
}

bool use(const ClientState& player, int32_t x, int32_t y, int32_t z) {
    const string name = trueBlockAt(x, y, z);
    BlockDesc b;
    if (!handOperable(name) || !decodeAt(x, y, z, b)) return false;
    const Kind kind = kindOf(name);

    if (kind == Kind::Button) {
        const bool pending = g_releases[currentDimension()].count(make_tuple(x, y, z)) > 0;
        if (b.states["button_pressed_bit"].i) {
            if (!pending) schedule(name, x, y, z);        // a map saved mid-press: release it from now
            return true;
        }
        b.states["button_pressed_bit"].i = 1;
        write(b, x, y, z);
        schedule(name, x, y, z);
        sound(soundName(name, true), x, y, z, kPressPitch);
        return true;
    }

    bool open = b.states["open_bit"].i != 0;
    if (kind == Kind::Door) {
        int32_t otherY = y;
        BlockDesc other;
        const bool paired = partnerOf(b, x, y, z, otherY, other);
        const bool upper = b.states["upper_block_bit"].i != 0;
        if (!paired) {
            b.states["open_bit"].i = !open;
            write(b, x, y, z);
        } else {
            BlockDesc& low = upper ? other : b;
            BlockDesc& high = upper ? b : other;
            open = low.states["open_bit"].i != 0;                       // the lower half owns open and direction
            low.states["open_bit"].i = high.states["open_bit"].i = !open;
            low.states["door_hinge_bit"] = high.states["door_hinge_bit"];    // the upper half owns the hinge
            high.states["minecraft:cardinal_direction"] = low.states["minecraft:cardinal_direction"];
            beginEditBatch();
            write(low, x, upper ? otherY : y, z);
            write(high, x, upper ? y : otherY, z);
            endEditBatch();
        }
    } else {
        if (kind == Kind::Gate && !open && isfinite(player.yaw)) {      // a gate swings away from the player
            float yaw = fmodf(player.yaw, 360.0f);
            if (yaw < 0) yaw += 360.0f;
            const int look = int(floorf((yaw + 45.0f) / 90.0f)) & 3;
            string& facing = b.states["minecraft:cardinal_direction"].s;
            if (facing == kCardinal[(look + 2) & 3]) facing = kCardinal[look];
        }
        b.states["open_bit"].i = !open;
        write(b, x, y, z);
    }
    const float pitch = kind == Kind::Lever ? (open ? kLeverOffPitch : kLeverOnPitch) : doorPitch();
    sound(soundName(name, !open), x, y, z, pitch);
    return true;
}

void tick() {
    for (int d = 0; d < kDimensionCount; d++) {
        if (g_releases[d].empty()) continue;
        DimensionScope scope(d);
        for (auto it = g_releases[d].begin(); it != g_releases[d].end();) {
            if (--it->second.ticks > 0) { ++it; continue; }
            const auto [x, y, z] = it->first;
            const string name = it->second.name;
            it = g_releases[d].erase(it);
            g_changed = true;
            release(name, x, y, z);
        }
    }
    if (g_sinceSave < kSaveEveryTicks) g_sinceSave++;
    else if (g_changed) save();
}

void save() {
    if (g_stateDir.empty()) return;
    g_changed = false;
    g_sinceSave = 0;
    for (int d = 0; d < kDimensionCount; d++) {
        const string path = dimensionDir(g_stateDir, d) + "/button_ticks.nbt";
        if (g_releases[d].empty()) { removeFile(path); continue; }
        const auto number = [](int64_t v) { Tag t; t.type = 3; t.i = v; return t; };
        Tag list;
        list.type = 9;
        list.elemType = 10;
        for (const auto& [at, r] : g_releases[d]) {
            Tag e;
            e.type = 10;
            e.fields["x"] = number(get<0>(at));
            e.fields["y"] = number(get<1>(at));
            e.fields["z"] = number(get<2>(at));
            e.fields["ticks"] = number(r.ticks);
            Tag n;
            n.type = 8;
            n.s = r.name;
            e.fields["name"] = n;
            list.list.push_back(e);
        }
        Tag root;
        root.type = 10;
        root.fields["Buttons"] = list;
        if (!writeNbtFile(path, root)) { g_changed = true; cout << "[Openables] could not write " << path << "\n"; }
    }
}

void load(const string& stateDir) {
    g_stateDir = stateDir;
    g_changed = false;
    g_sinceSave = kSaveEveryTicks;
    size_t restored = 0, skipped = 0;
    for (int d = 0; d < kDimensionCount; d++) {
        g_releases[d].clear();
        Tag root;
        if (!readNbtFile(dimensionDir(stateDir, d) + "/button_ticks.nbt", root)) continue;
        const Tag* list = root.get("Buttons");
        if (!list || list->type != 9) { skipped++; continue; }
        for (const Tag& e : list->list) {
            const Tag *x = e.get("x"), *y = e.get("y"), *z = e.get("z"), *t = e.get("ticks"), *n = e.get("name");
            if (!x || !y || !z || !t || !n || x->type != 3 || y->type != 3 || z->type != 3 || t->type != 3 || n->type != 8 ||
                kindOf(n->s) != Kind::Button || y->i < dimensionMinYOf(d) || y->i > dimensionMaxYOf(d)) { skipped++; continue; }
            const int ticks = int(t->i < 1 ? 1 : t->i > kWoodButtonTicks ? kWoodButtonTicks : t->i);
            g_releases[d][make_tuple(int32_t(x->i), int32_t(y->i), int32_t(z->i))] = {n->s, ticks};
            restored++;
        }
    }
    if (restored || skipped)
        cout << "[Openables] " << restored << " pressed button(s) restored" << (skipped ? ", " + to_string(skipped) + " bad entries skipped" : string()) << "\n";
}

size_t pendingReleases() {
    size_t n = 0;
    for (const auto& m : g_releases) n += m.size();
    return n;
}

}  // namespace openables
