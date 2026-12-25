#include "Gravity.h"
#include "WorldEdits.h"
#include "../Packets/BlockPlacement.h"        // blockIsReplaceable
#include "../Packets/UpdateBlockBroadcast.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/PlayerInventory.h"
#include "ItemEntities.h"
#include "Openables.h"
#include "../../LBNet/Server/Server.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <algorithm>
#include <iostream>
#include <set>
#include <tuple>
#include <vector>

namespace {

// Same constants as vanilla FallingBlockEntity: velocity += -0.04 per tick, then *= 0.98 drag.
constexpr float kGravity = 0.04f, kDrag = 0.98f;

// Runtime/unique id range for these entities. Players use 1 (self view) and 2 + index, so stay far above that.
int64_t g_nextEntityId = 100000;

struct Falling {
    int64_t id = 0;
    int dim = currentDimension();
    string name;          // "minecraft:sand"
    int32_t hash = 0;     // full block state (anvil direction, concrete colour, ...)
    int32_t x = 0, z = 0;
    float y = 0;          // feet position == bottom of the block, in world units
    float vy = 0;
    int32_t startY = 0;   // cell it started falling from: it must never end up higher than this
};
vector<Falling> g_falling;
uint64_t g_revision = 0;
set<tuple<int, int32_t, int32_t, int32_t>> g_dirty;   // dimension, x, y, z;   // cells edited since the last tick, see gravityNoteEdit()
chrono::steady_clock::time_point g_lastTick;

string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool endsWith(const string& s, const char* suf) {
    const size_t l = string(suf).size();
    return s.size() >= l && s.compare(s.size() - l, l, suf) == 0;
}

void broadcast(const vector<uint8_t>& packet) {
    forEachViewer([&](ClientState& c) {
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
bool passable(int32_t x, int32_t y, int32_t z) {
    return blockIsReplaceable(trueBlockAt(x, y, z)) || openables::isOpenTrapdoor(x, y, z);
}

// Turns the block at (x, y, z) into a falling entity.
void startFall(int32_t x, int32_t y, int32_t z) {
    Falling f;
    f.id = g_nextEntityId++;
    f.name = trueBlockAt(x, y, z);
    f.hash = trueBlockHashAt(x, y, z);          // read BEFORE the edit: it carries the block's exact state
    f.x = x; f.z = z; f.y = (float)y; f.vy = 0; f.startY = y;

    recordBlockEdit(x, y, z, "minecraft:air");
    broadcastUpdateBlock(x, y, z, defaultBlockHash("minecraft:air"));
    sendAddFallingBlock(f);
    g_falling.push_back(f);
    g_revision++;
    std::cout << "[Gravity] " << f.name << " at (" << x << ", " << y << ", " << z << ") starts falling (entity " << f.id << ")\n";
}

// Turns a falling block with no room left into an item on the ground, like vanilla does, so it is not lost.
void dropAsItem(const Falling& f, int32_t y) {
    ResolvedItem item;
    if (!resolveItemName(f.name, 0, item)) return;
    ClientState::ItemStackSlot stack;
    stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
    stack.nbt = item.nbt; stack.count = 1;
    spawnBlockDrop(stack, f.x, y, f.z);
}

// Puts the block into the world at the cell where the entity came to rest and removes the entity.
void land(const Falling& f, int32_t landY) {
    sendRemoveFallingBlock(f);
    // Someone may have built into the landing cell while the block was in the air: rest on top of it, but never
    // above the cell it started from.
    while (landY <= dimensionMaxY() && !passable(f.x, landY, f.z)) landY++;
    if (landY < dimensionMinY() || landY > dimensionMaxY()) return;
    // Coming to rest inside an open trapdoor would overwrite it: drop the item instead.
    if (landY > f.startY || openables::isOpenTrapdoor(f.x, landY, f.z)) { dropAsItem(f, landY); return; }
    recordBlockEdit(f.x, landY, f.z, f.name, f.hash);
    broadcastUpdateBlock(f.x, landY, f.z, f.hash);
    std::cout << "[Gravity] " << f.name << " landed at (" << f.x << ", " << landY << ", " << f.z << ")\n";
}

// First cell at or below `fromCell` that is free but has something solid under it (or the world floor).
int32_t restingCell(int32_t x, int32_t z, int32_t fromCell) {
    int32_t y = fromCell;
    while (y > dimensionMinY() && passable(x, y - 1, z)) y--;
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
        if (k < dimensionMinY()) { sendRemoveFallingBlock(f); std::cout << "[Gravity] " << f.name << " fell out of the world\n"; return true; }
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
    for (int32_t yy = y; yy <= dimensionMaxY(); yy++) {
        const string name = trueBlockAt(x, yy, z);
        if (isGravityBlock(name)) {
            if (yy - 1 >= dimensionMinY() && passable(x, yy - 1, z)) startFall(x, yy, z);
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
    set<tuple<int, int32_t, int32_t, int32_t>> batch;
    batch.swap(g_dirty);
    int budget = 1024;                                   // per tick, so one huge edit cannot stall the network loop
    for (auto it = batch.begin(); it != batch.end(); ++it) {
        if (budget-- <= 0) { g_dirty.insert(it, batch.end()); break; }
        DimensionScope scope(get<0>(*it));
        gravityCheckAround(get<1>(*it), get<2>(*it), get<3>(*it));
        openables::dropUnsupported(get<1>(*it), get<2>(*it), get<3>(*it));
    }
}

// ONE game tick of every falling block (the tick system calls this 20 times a second).
void tickFallingBlocks() {
    processDirtyCells();
    for (size_t i = 0; i < g_falling.size();) {
        DimensionScope scope(g_falling[i].dim);
        if (stepFalling(g_falling[i])) { g_falling.erase(g_falling.begin() + i); g_revision++; }
        else i++;
    }
}

bool gravityHasRoom(int32_t x, int32_t y, int32_t z) {
    int32_t landing = restingCell(x, z, y);
    for (const Falling& f : g_falling)
        if (f.dim == currentDimension() && f.x == x && f.z == z && f.y <= (float)y) landing++;   // each one lands first and takes a cell
    return landing <= y;
}

bool fallingBlocksActive() { return !g_falling.empty() || !g_dirty.empty(); }

void gravityNoteEdit(int32_t x, int32_t y, int32_t z) { g_dirty.insert(make_tuple(currentDimension(), x, y, z)); }

void landAllFallingBlocksNow() {
    for (const Falling& f : g_falling) {
        DimensionScope scope(f.dim);
        const int32_t cell = restingCell(f.x, f.z, (int32_t)floorf(f.y));
        // Nothing below it at all (a void column outside the map): while running such a block falls out of the world,
        // so it must not be placed at the very bottom now.
        if (cell <= dimensionMinY() && passable(f.x, cell, f.z)) {
            std::cout << "[Gravity] " << f.name << " over empty space at (" << f.x << ", " << f.z << ") is dropped at shutdown\n";
            continue;
        }
        land(f, cell);
    }
    g_falling.clear();
    g_revision++;
}

static void settleDimension() {
    // Collect first: landing a block edits g_blockEdits.
    vector<tuple<int32_t, int32_t, int32_t>> cells;           // (y, x, z) so a plain sort puts the lowest blocks first
    for (const auto& e : blockEdits())
        if (isGravityBlock(e.second.name)) cells.push_back(make_tuple(get<1>(e.first), get<0>(e.first), get<2>(e.first)));
    sort(cells.begin(), cells.end());

    int moved = 0, lost = 0;
    for (const auto& c : cells) {
        const int32_t y = get<0>(c), x = get<1>(c), z = get<2>(c);
        const string name = trueBlockAt(x, y, z);
        if (!isGravityBlock(name) || y - 1 < dimensionMinY() || !passable(x, y - 1, z)) continue;   // supported (or changed meanwhile)
        const int32_t hash = trueBlockHashAt(x, y, z);
        recordBlockEdit(x, y, z, "minecraft:air");
        int32_t landY = restingCell(x, z, y);
        while (landY < y && openables::isOpenTrapdoor(x, landY, z)) landY++;          // never overwrite the trapdoor
        if (landY <= dimensionMinY() && passable(x, landY, z)) { lost++; continue; }                 // nothing below at all: fell out of the world
        recordBlockEdit(x, landY, z, name, hash);
        moved++;
    }
    if (moved || lost)
        std::cout << "[Gravity] Startup: dropped " << moved << " saved floating gravity block(s) to the ground"
                  << (lost ? ", " + to_string(lost) + " fell out of the world" : string()) << "\n";
    g_dirty.clear();
}

void settleLooseGravityBlocksNow() {
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        settleDimension();
    }
}

uint64_t fallingBlocksRevision() { return g_revision; }

Tag saveFallingBlocks() {
    Tag list;
    list.type = 9;
    list.elemType = 10;
    auto num = [](uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; };
    for (const Falling& f : g_falling) {
        Tag t, name;
        t.type = 10;
        name.type = 8;
        name.s = f.name;
        int32_t bits;
        memcpy(&bits, &f.y, 4);
        t.fields["Name"] = name;
        t.fields["Hash"] = num(3, f.hash);
        t.fields["x"] = num(3, f.x);
        t.fields["y"] = num(5, bits);
        t.fields["z"] = num(3, f.z);
        t.fields["StartY"] = num(3, f.startY);
        t.fields["Dim"] = num(3, f.dim);
        list.list.push_back(std::move(t));
    }
    return list;
}

void loadFallingBlocks(const Tag& list) {
    for (const Tag& t : list.list) {
        const Tag *name = t.get("Name"), *hash = t.get("Hash"), *x = t.get("x"), *y = t.get("y"), *z = t.get("z"), *start = t.get("StartY");
        const Tag* dim = t.get("Dim");
        DimensionScope scope(dim ? int(dim->i) : kOverworld);
        Falling f;
        if (name && hash && x && y && z && start) {
            const int32_t bits = int32_t(y->i);
            memcpy(&f.y, &bits, 4);
        }
        if (!name || !hash || !x || !y || !z || !start || !(f.y >= dimensionMinY() && f.y <= dimensionMaxY())) {
            std::cout << "[Gravity] a damaged saved falling block was skipped\n";
            continue;
        }
        f.id = g_nextEntityId++;
        f.name = name->s;
        f.hash = int32_t(hash->i);
        f.x = int32_t(x->i);
        f.z = int32_t(z->i);
        f.startY = int32_t(start->i);
        g_falling.push_back(f);
        g_revision++;
    }
    g_lastTick = chrono::steady_clock::now();
}
