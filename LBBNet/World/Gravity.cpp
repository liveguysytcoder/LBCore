#include "Gravity.h"
#include "WorldEdits.h"
#include "../Packets/BlockPlacement.h"        // blockIsReplaceable
#include "../Packets/UpdateBlockBroadcast.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include <chrono>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <set>
#include <tuple>
#include <vector>

namespace {
constexpr int32_t kMinY = -64, kMaxY = 319;

// Same constants as vanilla FallingBlockEntity: velocity += -0.04 per tick, then *= 0.98 drag.
constexpr float kGravity = 0.04f, kDrag = 0.98f;

// Runtime/unique id range for these entities. Players use 1 (self view) and 2 + index, so stay far above that.
int64_t g_nextEntityId = 100000;

struct Falling {
    int64_t id = 0;
    string name;          // "minecraft:sand"
    int32_t hash = 0;     // full block state (anvil direction, concrete colour, ...)
    int32_t x = 0, z = 0;
    float y = 0;          // feet position == bottom of the block, in world units
    float vy = 0;
};
vector<Falling> g_falling;
set<tuple<int32_t, int32_t, int32_t>> g_dirty;   // cells edited since the last tick, see gravityNoteEdit()
chrono::steady_clock::time_point g_lastTick;

string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool endsWith(const string& s, const char* suf) {
    const size_t l = string(suf).size();
    return s.size() >= l && s.compare(s.size() - l, l, suf) == 0;
}

void broadcast(const vector<uint8_t>& packet) {
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

// ---- packets ------------------------------------------------------------------------------------------------------
// AddActor (13), layout per the Mojang docs (AddActorPacketPayload): Target Actor ID, Target Runtime ID, Actor Type,
// Position, Velocity, Rotation (Vec2), Y Head Rotation, Y Body Rotation, Attributes List, Actor Data, Synched
// Properties, Actor Links, Passenger Block Data (optional).
void sendAddFallingBlock(const Falling& f) {
    vector<uint8_t> p;
    writeVarInt(p, 13);
    writeZigZag64(p, f.id);                     // unique id (int64, zigzag)
    writeVarInt64(p, (uint64_t)f.id);           // runtime id (uint64, varint)
    writeString(p, "minecraft:falling_block");
    writeFloat(p, f.x + 0.5f); writeFloat(p, f.y); writeFloat(p, f.z + 0.5f);   // position (feet, centred in the column)
    writeFloat(p, 0.0f); writeFloat(p, 0.0f); writeFloat(p, 0.0f);             // velocity
    writeFloat(p, 0.0f); writeFloat(p, 0.0f);                                  // rotation: pitch, yaw
    writeFloat(p, 0.0f);                                                       // y head rotation
    writeFloat(p, 0.0f);                                                       // y body rotation
    writeVarInt(p, 0);                                                         // attributes: none

    // Actor Data = SynchedActorDataList. The block shown is ActorDataIDs::VARIANT (key 2), an Int holding the block's
    // network id (a hash on this server). Entry encoding exactly as SetEntityDataPacket.cpp already proved against the
    // client: key, variant index (Int = 2), the payload's own Type byte (2), then the zigzag-varint value.
    writeVarInt(p, 1);                          // entries
    writeVarInt(p, 2);                          //   key: VARIANT
    writeVarInt(p, 2);                          //   variant index: Int
    writeUByte(p, 2);                           //   payload Type: Int
    writeZigZag32(p, f.hash);                   //   value: block runtime id

    writeVarInt(p, 0);                          // synched properties: 0 int entries
    writeVarInt(p, 0);                          // synched properties: 0 float entries
    writeVarInt(p, 0);                          // actor links: none
    writeBool(p, false);                        // passenger block data: absent
    broadcast(p);
}

// MoveActorAbsolute (18): Runtime ID, Header (uint8 bit flags), Position (3 floats), Rotation X / Y / Y-head (uint8).
void sendMoveFallingBlock(const Falling& f) {
    vector<uint8_t> p;
    writeVarInt(p, 18);
    writeVarInt64(p, (uint64_t)f.id);
    writeUByte(p, 0);                           // header: not on ground, no teleport
    writeFloat(p, f.x + 0.5f); writeFloat(p, f.y); writeFloat(p, f.z + 0.5f);
    writeUByte(p, 0); writeUByte(p, 0); writeUByte(p, 0);
    broadcast(p);
}

// RemoveActor (14): the unique id.
void sendRemoveFallingBlock(const Falling& f) {
    vector<uint8_t> p;
    writeVarInt(p, 14);
    writeZigZag64(p, f.id);
    broadcast(p);
}

// ---- world --------------------------------------------------------------------------------------------------------
bool passable(int32_t x, int32_t y, int32_t z) { return blockIsReplaceable(trueBlockAt(x, y, z)); }

// Turns the block at (x, y, z) into a falling entity.
void startFall(int32_t x, int32_t y, int32_t z) {
    Falling f;
    f.id = g_nextEntityId++;
    f.name = trueBlockAt(x, y, z);
    f.hash = trueBlockHashAt(x, y, z);          // read BEFORE the edit: it carries the block's exact state
    f.x = x; f.z = z; f.y = (float)y; f.vy = 0;

    recordBlockEdit(x, y, z, "minecraft:air");
    broadcastUpdateBlock(x, y, z, defaultBlockHash("minecraft:air"));
    sendAddFallingBlock(f);
    g_falling.push_back(f);
    std::cout << "[Gravity] " << f.name << " at (" << x << ", " << y << ", " << z << ") starts falling (entity " << f.id << ")\n";
}

// Puts the block into the world at the cell where the entity came to rest and removes the entity.
void land(const Falling& f, int32_t landY) {
    sendRemoveFallingBlock(f);
    // Someone may have built into the landing cell while the block was in the air: rest on top of it instead.
    while (landY <= kMaxY && !passable(f.x, landY, f.z)) landY++;
    if (landY < kMinY || landY > kMaxY) return;
    recordBlockEdit(f.x, landY, f.z, f.name, f.hash);
    broadcastUpdateBlock(f.x, landY, f.z, f.hash);
    std::cout << "[Gravity] " << f.name << " landed at (" << f.x << ", " << landY << ", " << f.z << ")\n";
}

// First cell at or below `fromCell` that is free but has something solid under it (or the world floor).
int32_t restingCell(int32_t x, int32_t z, int32_t fromCell) {
    int32_t y = fromCell;
    while (y > kMinY && passable(x, y - 1, z)) y--;
    return y;
}

// One 20 Hz step of one falling block. Returns true when it is finished (landed or fell out of the world).
bool stepFalling(Falling& f) {
    f.vy = (f.vy - kGravity) * kDrag;
    const float newY = f.y + f.vy;

    // Everything between the old and the new feet position is swept for a solid block, so a fast block cannot
    // tunnel through a thin floor: cells floor(f.y)-1 down to floor(newY).
    const int32_t top = (int32_t)floorf(f.y) - 1, bottom = (int32_t)floorf(newY);
    for (int32_t k = top; k >= bottom; k--) {
        if (k < kMinY) { sendRemoveFallingBlock(f); std::cout << "[Gravity] " << f.name << " fell out of the world\n"; return true; }
        if (!passable(f.x, k, f.z)) { land(f, k + 1); return true; }
    }
    f.y = newY;
    sendMoveFallingBlock(f);
    return false;
}
}  // namespace

bool isGravityBlock(const string& blockName) {
    const string s = bare(blockName);
    return s == "sand" || s == "red_sand" || s == "gravel" || s == "anvil" || s == "chipped_anvil" || s == "damaged_anvil" ||
           s == "dragon_egg" || s == "concrete_powder" || endsWith(s, "_concrete_powder");
}

void gravityCheckAround(int32_t x, int32_t y, int32_t z) {
    // Scan up the column starting at the changed cell. The changed cell itself may be a gravity block that was just
    // placed, or now-empty air under a tower; everything directly above it is checked while it is a gravity block.
    for (int32_t yy = y; yy <= kMaxY; yy++) {
        const string name = trueBlockAt(x, yy, z);
        if (isGravityBlock(name)) {
            if (yy - 1 >= kMinY && passable(x, yy - 1, z)) startFall(x, yy, z);
            continue;                                   // supported (or already launched): check the block above it
        }
        if (yy == y) continue;                          // the changed cell was not a gravity block: look above it
        break;                                          // end of the tower
    }
}

// Re-checks every cell edited since the last tick. gravityCheckAround() itself edits blocks (a block starts to fall,
// a block lands), which queues more cells into the (new, empty) g_dirty set -- those are checked next tick and end
// quickly: a supported block does nothing and a launched one leaves air above it.
void processDirtyCells() {
    if (g_dirty.empty()) return;
    set<tuple<int32_t, int32_t, int32_t>> batch;
    batch.swap(g_dirty);
    int budget = 1024;                                   // per tick, so one huge edit cannot stall the network loop
    for (auto it = batch.begin(); it != batch.end(); ++it) {
        if (budget-- <= 0) { g_dirty.insert(it, batch.end()); break; }
        gravityCheckAround(get<0>(*it), get<1>(*it), get<2>(*it));
    }
}

void tickFallingBlocks() {
    processDirtyCells();
    if (g_falling.empty()) { g_lastTick = chrono::steady_clock::now(); return; }
    const auto now = chrono::steady_clock::now();
    const chrono::milliseconds step(50);
    int steps = 0;
    while (now - g_lastTick >= step && steps < 4) {       // at most 4 catch-up ticks after a stall
        g_lastTick += step;
        steps++;
        for (size_t i = 0; i < g_falling.size();) {
            if (stepFalling(g_falling[i])) g_falling.erase(g_falling.begin() + i);
            else i++;
        }
    }
    if (steps == 4) g_lastTick = now;                     // drop the backlog instead of racing to catch up
}

bool fallingBlocksActive() { return !g_falling.empty() || !g_dirty.empty(); }

void gravityNoteEdit(int32_t x, int32_t y, int32_t z) { g_dirty.insert(make_tuple(x, y, z)); }

void landAllFallingBlocksNow() {
    for (const Falling& f : g_falling) land(f, restingCell(f.x, f.z, (int32_t)floorf(f.y)));
    g_falling.clear();
}

void settleLooseGravityBlocksNow() {
    // Collect first: landing a block edits g_blockEdits.
    vector<tuple<int32_t, int32_t, int32_t>> cells;           // (y, x, z) so a plain sort puts the lowest blocks first
    for (const auto& e : g_blockEdits)
        if (isGravityBlock(e.second.name)) cells.push_back(make_tuple(get<1>(e.first), get<0>(e.first), get<2>(e.first)));
    sort(cells.begin(), cells.end());

    int moved = 0, lost = 0;
    for (const auto& c : cells) {
        const int32_t y = get<0>(c), x = get<1>(c), z = get<2>(c);
        const string name = trueBlockAt(x, y, z);
        if (!isGravityBlock(name) || y - 1 < kMinY || !passable(x, y - 1, z)) continue;   // supported (or changed meanwhile)
        const int32_t hash = trueBlockHashAt(x, y, z);
        recordBlockEdit(x, y, z, "minecraft:air");
        const int32_t landY = restingCell(x, z, y);
        if (landY <= kMinY && passable(x, landY, z)) { lost++; continue; }                 // nothing below at all: fell out of the world
        recordBlockEdit(x, landY, z, name, hash);
        moved++;
    }
    if (moved || lost)
        std::cout << "[Gravity] Startup: dropped " << moved << " saved floating gravity block(s) to the ground"
                  << (lost ? ", " + to_string(lost) + " fell out of the world" : string()) << "\n";
    g_dirty.clear();
}
