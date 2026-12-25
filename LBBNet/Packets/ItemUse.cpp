#include "../Server/FurnaceUI.h"
#include "../Server/BrewingUI.h"
#include "ItemUse.h"
#include "BlockSounds.h"
#include "Bucket.h"
#include "ChestView.h"
#include "DataTypeHelper.h"
#include "BlockPlacement.h"
#include "BlockHash.h"
#include "UpdateBlockBroadcast.h"
#include "ReachCheck.h"
#include "GameMode.h"
#include "../Server/Protection.h"
#include "../Server/ToolUse.h"
#include "../Server/Crafting.h"
#include "../Server/MapNet.h"
#include "../Server/ProjectileRules.h"
#include "../Server/RangedUse.h"
#include "CreativeItemData.h"
#include "ItemLookup.h"
#include "InventoryActions.h"
#include "Equipment.h"
#include "GamePacketSender.h"
#include "InventoryContentPacket.h"
#include "../../LBNet/Server/Server.h"
#include "../World/WorldEdits.h"
#include "../World/WorldState.h"
#include "../World/Openables.h"
#include "../World/Gravity.h"
#include <cmath>
#include <stdexcept>
#include <iostream>

namespace {
constexpr uint32_t kTypeUseItem = 2;

struct HeldDesc { int16_t id; uint16_t count; int32_t blockRuntimeId; };

HeldDesc readStackDescriptor(const vector<uint8_t>& d, size_t& off) {
    HeldDesc h{};
    h.id = readShort(d, off);
    h.count = readUShort(d, off);
    readVarInt(d, off);                                    // aux
    if (readBool(d, off)) readZigZag32(d, off);            // stack net id
    h.blockRuntimeId = (int32_t)readVarInt(d, off);
    uint32_t extra = readVarInt(d, off);                   // user data blob, skipped whole
    if (off + extra > d.size()) throw std::out_of_range("item user data");
    off += extra;
    return h;
}

// docStyle=true : every "optional" in the docs carries a presence byte.
// docStyle=false: gated optionals (legacy slots only when request id != 0, container id only for container sources).
bool parseOnce(const vector<uint8_t>& d, size_t off, bool standalone, bool docStyle, ItemUseTx& o, size_t& endOff) {
    try {
        int32_t legacyId = readZigZag32(d, off);
        bool hasLegacy = docStyle ? readBool(d, off) : (legacyId != 0);
        if (hasLegacy) {
            uint32_t n = readVarInt(d, off);
            if (n > 64) return false;
            for (uint32_t i = 0; i < n; i++) { readUByte(d, off); uint32_t sc = readVarInt(d, off); if (sc > 64) return false; off += sc; }
        }
        if (standalone) { if (readVarInt(d, off) != kTypeUseItem) return false; }
        uint32_t actions = readVarInt(d, off);
        if (actions > 64) return false;
        for (uint32_t i = 0; i < actions; i++) {
            uint32_t srcType = readVarInt(d, off);
            if (docStyle) { if (readBool(d, off)) readUByte(d, off); if (readBool(d, off)) readVarInt(d, off); }
            else { if (srcType == 0 || srcType == 99999) readZigZag32(d, off); else if (srcType == 2) readVarInt(d, off); }
            readVarInt(d, off);
            readStackDescriptor(d, off); readStackDescriptor(d, off);
        }
        o.actionType = readZigZag32(d, off);
        o.trigger = readUByte(d, off);
        o.bx = readZigZag32(d, off); o.by = readZigZag32(d, off); o.bz = readZigZag32(d, off);
        o.face = readUByte(d, off);
        o.hotbarSlot = readZigZag32(d, off);
        o.hand = readUByte(d, off);
        o.heldId = readStackDescriptor(d, off).id;
        o.fromX = readFloat(d, off); o.fromY = readFloat(d, off); o.fromZ = readFloat(d, off);
        o.clickX = readFloat(d, off); o.clickY = readFloat(d, off); o.clickZ = readFloat(d, off);
        o.targetBlockId = readVarInt(d, off);
        readUByte(d, off); readUByte(d, off);              // client prediction, cooldown state
        endOff = off;
        return o.actionType >= 0 && o.actionType <= 3 && o.face <= 5 && o.hand <= 1 && o.trigger <= 2 &&
               o.hotbarSlot >= -1 && o.hotbarSlot <= 35 && std::isfinite(o.fromX) &&
               // Held-button placements (trigger 2, bridging) report click positions outside the 0..1 block cube,
               // so only reject garbage here.
               std::fabs(o.clickX) < 64.0f && std::fabs(o.clickY) < 64.0f && std::fabs(o.clickZ) < 64.0f;
    } catch (const std::exception&) { return false; }
}

// LevelSoundEvent (123), sent to every spawned player. In protocol 2259 the first field (SoundEventIdentifier) is a STRING
// ("place", "break", "item.use.on" ... -- PocketMine's LevelSoundEvent constants are these same strings), NOT the old
// varuint32 enum. Layout: Sound Event (string), Position (Vec3), Data (varint32 = block runtime id/hash), Actor Identifier
// (string), Is Baby, Is Global (bool), Actor Unique Id (int64), Fire At Position (OPTIONAL Vec3: bool + 12 bytes if true).
//
// DO NOT "fix" this to an integer id: two earlier attempts did that (integer id, then integer id + required Vec3) and the
// client answered both with PacketViolationWarning (packetId 123) and dropped the connection on the first placed block.
// This original layout was accepted by the client for every placement (75/75 in the first log, zero violations).
// If a client ever reports a violation for packet 123, handlePlaceSoundViolation() switches place sounds off for the rest
// of the run instead of kicking every player on every block.
bool g_placeSoundsEnabled = true;
[[maybe_unused]] void broadcastPlaceSound(int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    if (!g_placeSoundsEnabled) return;
    vector<uint8_t> packet;
    writeVarInt(packet, 123);
    writeString(packet, "place");      // Sound Event identifier
    writeFloat(packet, x + 0.5f); writeFloat(packet, y + 0.5f); writeFloat(packet, z + 0.5f);
    writeZigZag32(packet, blockHash);  // Data: the placed block's runtime id (= its hash on this server)
    writeString(packet, ":");          // no actor
    writeBool(packet, false);          // Is Baby
    writeBool(packet, false);          // Is Global
    writeInt64(packet, -1);            // Actor Unique Id
    writeBool(packet, false);          // Fire At Position: not present (optional)
    forEachViewer([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

// The client predicts a placement (block appears, one item leaves the hand) before the server answers. When the server
// refuses, BOTH have to be undone: the two cells the client may have changed, and the held stack. Restoring only the
// block left the client with an empty hand while the server still had the item ("gravel appears out of nowhere").
void rejectPlacement(int sock, sockaddr_in clientAddr, ClientState& s, const ItemUseTx& tx, int32_t nx, int32_t ny, int32_t nz) {
    std::cout << "[PlaceDebug] reverted placement at (" << nx << ", " << ny << ", " << nz << "), block there: " << trueBlockAt(nx, ny, nz) << "\n";
    sendUpdateBlockTo(s, tx.bx, tx.by, tx.bz, trueBlockHashAt(tx.bx, tx.by, tx.bz));
    sendUpdateBlockTo(s, nx, ny, nz, trueBlockHashAt(nx, ny, nz));
    const uint8_t sel = s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0;
    sendInventorySlot(sock, clientAddr, s, InventoryWindowId::Inventory, sel, s.mainInventory[sel]);
}
}  // namespace

bool readItemUseTransaction(const vector<uint8_t>& d, size_t& off, bool standalone, ItemUseTx& out) {
    size_t end = off;
    for (int style = 0; style < 2; style++) {
        ItemUseTx t;
        if (parseOnce(d, off, standalone, style == 0, t, end)) { out = t; off = end; return true; }
    }
    return false;
}

void handleItemUse(int sock, sockaddr_in clientAddr, ClientState& state, const ItemUseTx& tx) {
    std::cout << "[PlaceDebug] use action=" << tx.actionType << " trigger=" << (int)tx.trigger << " face=" << (int)tx.face
              << " block=(" << tx.bx << ", " << tx.by << ", " << tx.bz << ")\n";
    if (state.vit.dead) return;                                     // on the death screen
    if (tx.actionType != 0 && tx.actionType != 1) return;           // only "place" / "use"
    if (tx.hotbarSlot >= 0 && tx.hotbarSlot < 9) state.selectedHotbarSlot = (uint8_t)tx.hotbarSlot;
    const uint8_t sel = state.selectedHotbarSlot < 9 ? state.selectedHotbarSlot : 0;
    ClientState::ItemStackSlot& held = state.mainInventory[sel];

    // An empty map used in the air becomes a filled map of the surroundings.
    if (tx.actionType == 1 && maps::useEmptyMap(state)) return;

    // Bows, crossbows, tridents and throwables (RangedUse.cpp). Click in the air only.
    if (tx.actionType == 1 && !state.vit.dead && rangedUse::onUse(state)) return;

    // The cell next to the clicked face: where the client predicts the new block.
    int32_t nx = tx.bx, ny = tx.by, nz = tx.bz;
    switch (tx.face) {
        case 0: ny--; break; case 1: ny++; break; case 2: nz--; break;
        case 3: nz++; break; case 4: nx--; break; case 5: nx++; break; default: break;
    }

    // Lobby protection: right-clicking a container (chest, furnace, ...) or a decoration (item frame, sign, ...)
    // is for operators only. Sneaking with something in hand skips the block's own use and places instead,
    // which is guarded below like any placement. A refusal puts back what the client may have shown.
    if (tx.actionType == 0 && !(state.isSneaking && held.count)) {
        const string clicked = trueBlockAt(tx.bx, tx.by, tx.bz);
        const protect::BlockUse use = protect::classifyBlockUse(clicked);
        if (use != protect::BlockUse::None &&
            !protect::guard(state, protect::actionForBlockUse(use), clicked)) {
            rejectPlacement(sock, clientAddr, state, tx, nx, ny, nz);
            return;
        }
    }

    // Doors, trapdoors, gates, levers and buttons (World/Openables.h). Whatever happens, a click on one never goes on
    // to place a block; iron doors and iron trapdoors are not ours, so placing against them works as before.
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && state.gameMode != gm::Spectator) {
        const string clicked = trueBlockAt(tx.bx, tx.by, tx.bz);
        if (openables::handOperable(clicked)) {
            const auto refuse = [&]() {
                rejectPlacement(sock, clientAddr, state, tx, nx, ny, nz);
                int32_t oy;
                if (openables::otherHalf(tx.bx, tx.by, tx.bz, oy))
                    sendUpdateBlockTo(state, tx.bx, oy, tx.bz, trueBlockHashAt(tx.bx, oy, tx.bz));
            };
            constexpr uint8_t kSimulationTick = 2;                  // a held button repeating itself
            if (tx.trigger == kSimulationTick || !protect::guard(state, protect::Action::UseDoor, clicked) ||
                !withinReach(state, tx.bx, tx.by, tx.bz) || !openables::use(state, tx.bx, tx.by, tx.bz))
                refuse();
            return;
        }
    }

    // Clicking a map chest opens it; sneaking with something in hand places a block instead.
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && withinReach(state, tx.bx, tx.by, tx.bz) &&
        openImportedChest(sock, clientAddr, state, tx.bx, tx.by, tx.bz))
        return;

    // Clicking a crafting table opens its 3x3 grid. It holds no items of its own, so lobby protection does not apply.
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && state.gameMode != gm::Spectator && crafting::enabled() &&
        withinReach(state, tx.bx, tx.by, tx.bz) && crafting::isCraftingTableBlock(trueBlockAt(tx.bx, tx.by, tx.bz))) {
        crafting::openTable(sock, clientAddr, state, tx.bx, tx.by, tx.bz);
        return;
    }

    // Stonecutter, smithing table, anvil, enchanting table, grindstone, loom: no items of their own, so (like the crafting table) open for everybody.
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && state.gameMode != gm::Spectator && crafting::enabled() &&
        withinReach(state, tx.bx, tx.by, tx.bz)) {
        const string blk = trueBlockAt(tx.bx, tx.by, tx.bz);
        const uint8_t station = crafting::stationForBlock(blk);
        if (station) { crafting::openStation(sock, clientAddr, state, station, tx.bx, tx.by, tx.bz); return; }
    }

    // Clicking a furnace, blast furnace or smoker opens its screen (lobby visitors were already stopped above).
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && state.gameMode != gm::Spectator && withinReach(state, tx.bx, tx.by, tx.bz) &&
        furnace::isFurnaceBlock(trueBlockAt(tx.bx, tx.by, tx.bz)) &&
        furnace::open(sock, clientAddr, state, tx.bx, tx.by, tx.bz))
        return;

    // Clicking a brewing stand opens its screen (lobby visitors were already stopped above).
    if (tx.actionType == 0 && !(state.isSneaking && held.count) && state.gameMode != gm::Spectator && withinReach(state, tx.bx, tx.by, tx.bz) &&
        brewing::isStandBlock(trueBlockAt(tx.bx, tx.by, tx.bz)) && brewing::open(sock, clientAddr, state, tx.bx, tx.by, tx.bz))
        return;

    // Hoe, axe and shovel change the clicked block (till, strip, path): see Server/ToolUse.h.
    if (tx.actionType == 0 && state.gameMode != gm::Spectator && tooluse::useOnBlock(state, tx)) return;

    // Snowballs, eggs, pearls and bottles are thrown when a block is clicked too.
    if (tx.actionType == 0 && projrules::throwableFor(held.name) && rangedUse::onUse(state)) return;

    // Server inventory is authoritative. Only creative may fall back to the client's claim: in survival a spam-clicking
    // client keeps sending "I hold gravel" after the server's stack is used up, which placed free blocks.
    string name = held.count ? held.name : (gm::isCreative(state.gameMode) ? itemNameForNetworkId(tx.heldId) : string());

    const auto reject = [&]() {
        rejectPlacement(sock, clientAddr, state, tx, nx, ny, nz);
        // The client may have drawn a door's upper half too.
        if (openables::kindOf(name) == openables::Kind::Door) sendUpdateBlockTo(state, nx, ny + 1, nz, trueBlockHashAt(nx, ny + 1, nz));
    };

    if (name.empty()) {
        std::cout << "[PlaceDebug] dropped: no item in hand\n";
        if (tx.actionType == 0) reject();
        return;
    }

    // Armor in hand: right-click equips it (air or block).
    if (armorSlotForItem(name) >= 0 && held.count) { equipArmorFromHotbar(sock, clientAddr, state, sel); return; }
    if (tx.actionType != 0) return;

    // Buckets: scoop / pour liquids (their own protection, reach and inventory rules).
    if (held.count && isBucketItem(name)) { handleBucketUse(sock, clientAddr, state, tx); return; }

    int32_t itemHash = held.count ? held.blockRuntimeId : 0;
    if (itemHash == 0) { const CreativeItemDef* d = creativeItemByName(name); if (d) itemHash = d->blockRuntimeId; }
    // The brewing stand's item is not a block item (it has no block runtime id), so its block is named here.
    const bool isStand = brewing::isStandBlock(name);
    if (isStand) itemHash = brewing::blockHash(false, false, false);
    // Door items have no block runtime id either; the block has the item's name.
    const bool isDoor = openables::kindOf(name) == openables::Kind::Door;
    if (isDoor) itemHash = openables::placedDoorHash(name, 0, false, false);
    if (itemHash == 0) {
        std::cout << "[Bedrock] " << name << " is not a placeable block item (no block runtime id)\n";
        return;
    }

    // Target position: replace the clicked block if it is replaceable (tall grass, snow...), else the face neighbour.
    int32_t px = tx.bx, py = tx.by, pz = tx.bz;
    if (!blockIsReplaceable(trueBlockAt(tx.bx, tx.by, tx.bz))) { px = nx; py = ny; pz = nz; }

    // Lobby protection: only operators place blocks (see Protection.h).
    if (!protect::guard(state, protect::Action::PlaceBlock, name)) { reject(); return; }
    if (!gm::canBuild(state.gameMode)) { std::cout << "[Bedrock] Rejected placement -- not allowed in " << gm::name(state.gameMode) << " mode\n"; reject(); return; }
    if (!withinReach(state, tx.bx, tx.by, tx.bz)) { std::cout << "[Bedrock] Rejected placement -- out of reach\n"; reject(); return; }
    if (py < dimensionMinY() || py > dimensionMaxY()) { reject(); return; }
    if (!blockIsReplaceable(trueBlockAt(px, py, pz))) { reject(); return; }
    // Vanilla survival rules: plants need dirt, torches/ladders need a solid face, rails need ground, ...
    if (!blockCanSurviveAt(name, px, py, pz, tx.face)) {
        std::cout << "[Bedrock] Rejected placement of " << name << " at (" << px << ", " << py << ", " << pz << ") -- nothing valid to support it\n";
        reject();
        return;
    }

    // Two-block-tall plants need room for the upper half too.
    const bool plant = isDoublePlant(name), tall = plant || isDoor;
    if (tall && (py + 1 > dimensionMaxY() || !blockIsReplaceable(trueBlockAt(px, py + 1, pz)))) {
        std::cout << "[Bedrock] Rejected placement of " << name << " at (" << px << ", " << py << ", " << pz << ") -- no room for the upper half\n";
        reject();
        return;
    }

    // Spam clicking: enough gravel / sand / ... is already falling to fill the column up to this cell.
    if (isGravityBlock(name) && !gravityHasRoom(px, py, pz)) { reject(); return; }

    PlaceContext ctx;
    ctx.face = tx.face; ctx.cx = std::fmin(std::fmax(tx.clickX, 0.0f), 1.0f); ctx.cy = std::fmin(std::fmax(tx.clickY, 0.0f), 1.0f);
    ctx.cz = std::fmin(std::fmax(tx.clickZ, 0.0f), 1.0f);
    ctx.yaw = state.yaw; ctx.pitch = state.pitch;
    int32_t hash = 0, upperHash = 0;
    if (isDoor) {
        const int look = int(std::floor((std::fmod(std::fmod(ctx.yaw, 360.0f) + 360.0f, 360.0f) + 45.0f) / 90.0f)) & 3;
        static const int ahead[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
        const int *l = ahead[(look + 3) & 3], *r = ahead[(look + 1) & 3];
        // Hinge on the right beside a door on the left (a double door), or when the right side has more wall.
        const auto wall = [&](const int* side) {
            int n = 0;
            for (int up = 0; up < 2; up++) n += !blockIsPassable(trueBlockAt(px + side[0], py + up, pz + side[1]));
            return n;
        };
        const bool doorLeft = openables::kindOf(trueBlockAt(px + l[0], py, pz + l[1])) == openables::Kind::Door;
        const bool doorRight = openables::kindOf(trueBlockAt(px + r[0], py, pz + r[1])) == openables::Kind::Door;
        const bool hingeRight = doorLeft || (!doorRight && wall(r) > wall(l));
        hash = openables::placedDoorHash(name, look, hingeRight, false);
        upperHash = openables::placedDoorHash(name, look, hingeRight, true);
    } else if (plant) {
        hash = doublePlantHash(name, false);
        upperHash = doublePlantHash(name, true);
    } else hash = isStand ? itemHash : orientedBlockHash(name, itemHash, ctx);

    // Do not wall the player into themselves (standing AABB 0.6 x 1.8, eye height 1.62).
    if (!blockIsPassable(name)) {
        const float fy = state.posY - 1.62f;
        const int height = isDoor ? 2 : 1;
        const bool overlap = state.posX + 0.29f > px && state.posX - 0.29f < px + 1 &&
                             state.posZ + 0.29f > pz && state.posZ - 0.29f < pz + 1 &&
                             fy + 1.79f > py && fy + 0.01f < py + height;
        if (overlap && !gm::isCreative(state.gameMode)) { reject(); return; }
        if (overlap && gm::isCreative(state.gameMode) && py == (int32_t)floorf(fy)) { reject(); return; }

        // Never place a block inside ANOTHER player either (same standing box).
        bool blocksOther = false;
        forEachViewer([&](ClientState& o) {
            if (&o == &state || !o.spawned || o.gameMode == gm::Spectator) return;
            const float ofy = o.posY - 1.62f;
            if (o.posX + 0.29f > px && o.posX - 0.29f < px + 1 && o.posZ + 0.29f > pz && o.posZ - 0.29f < pz + 1 &&
                ofy + 1.79f > py && ofy + 0.01f < py + height) blocksOther = true;
        });
        if (blocksOther) { std::cout << "[Bedrock] Rejected placement -- another player is standing there\n"; reject(); return; }
    }

    // Replacing one half of tall grass (or a fern) must not leave its other half floating in the air.
    const int32_t airHash = computeBlockHash("minecraft:air", {});
    for (int32_t cy : {py, py + 1}) {
        if (!tall && cy != py) break;
        const int half = doublePlantHalf(px, cy, pz);
        if (half == 0) continue;
        const int32_t oy = half == 1 ? cy + 1 : cy - 1;
        recordBlockEdit(px, oy, pz, "minecraft:air");
        broadcastUpdateBlock(px, oy, pz, airHash);
    }
    recordBlockEdit(px, py, pz, name, hash);
    broadcastUpdateBlock(px, py, pz, hash);
    if (tall) {
        recordBlockEdit(px, py + 1, pz, name, upperHash);
        broadcastUpdateBlock(px, py + 1, pz, upperHash);
    }
    Tag data;
    if (placedBlockData(name, px, py, pz, ctx.yaw, data)) {
        setBlockData(currentDimension(), data);
        vector<uint8_t> packet;
        writeVarInt(packet, 56);       // BlockActorData
        writeZigZag32(packet, px); writeZigZag32(packet, py); writeZigZag32(packet, pz);
        writeNetworkNbt(packet, data);
        forEachViewer([&](ClientState& c) {
            if (!c.spawned) return;
            queueGamePacket(c, packet);
            flushGamePackets(serverSocket, c.addr, c);
        });
    }
    // Placed into the clicked cell (it had become air, e.g. the gravel there just fell)? The client drew its block in
    // the neighbour cell instead, so clear that ghost.
    if (px != nx || py != ny || pz != nz) sendUpdateBlockTo(state, nx, ny, nz, trueBlockHashAt(nx, ny, nz));
    playBlockPlaceSound(px, py, pz, name);   // PlaySound "dig.<material>" (the LevelSoundEvent route was silent, see BlockSounds.h)
    std::cout << "[Bedrock] Placed " << name << " (hash " << hash << ") at (" << px << ", " << py << ", " << pz << ")\n";
    gravityCheckAround(px, py, pz);      // sand/gravel/anvil/... placed over air starts falling
    consumeHeldItem(sock, clientAddr, state, name);
}

void handlePlaceSoundViolation() {
    if (!g_placeSoundsEnabled) return;
    g_placeSoundsEnabled = false;
    std::cout << "[Sound] Client rejected LevelSoundEvent (123): place sounds are now DISABLED until restart\n";
}
