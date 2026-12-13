#include "ItemUse.h"
#include "BlockSounds.h"
#include "DataTypeHelper.h"
#include "BlockPlacement.h"
#include "UpdateBlockBroadcast.h"
#include "ReachCheck.h"
#include "GameMode.h"
#include "CreativeItemData.h"
#include "ItemLookup.h"
#include "InventoryActions.h"
#include "Equipment.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "../World/WorldEdits.h"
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
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void revert(ClientState& s, int32_t x, int32_t y, int32_t z) {
    std::cout << "[PlaceDebug] reverted placement at (" << x << ", " << y << ", " << z << "), block there: " << trueBlockAt(x, y, z) << "\n";
    sendUpdateBlockTo(s, x, y, z, trueBlockHashAt(x, y, z));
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
    if (tx.actionType != 0 && tx.actionType != 1) return;           // only "place" / "use"
    if (tx.hotbarSlot >= 0 && tx.hotbarSlot < 9) state.selectedHotbarSlot = (uint8_t)tx.hotbarSlot;
    const uint8_t sel = state.selectedHotbarSlot < 9 ? state.selectedHotbarSlot : 0;
    ClientState::ItemStackSlot& held = state.mainInventory[sel];

    string name = held.count ? held.name : itemNameForNetworkId(tx.heldId);   // server inventory is authoritative
    if (name.empty()) { std::cout << "[PlaceDebug] dropped: no item in hand\n"; return; }

    // Armor in hand: right-click equips it (air or block).
    if (armorSlotForItem(name) >= 0 && held.count) { equipArmorFromHotbar(sock, clientAddr, state, sel); return; }
    if (tx.actionType != 0) return;

    int32_t itemHash = held.count ? held.blockRuntimeId : 0;
    if (itemHash == 0) { const CreativeItemDef* d = creativeItemByName(name); if (d) itemHash = d->blockRuntimeId; }
    if (itemHash == 0) {
        std::cout << "[Bedrock] " << name << " is not a placeable block item (no block runtime id)\n";
        return;
    }

    // Target position: replace the clicked block if it is replaceable (tall grass, snow...), else the face neighbour.
    int32_t px = tx.bx, py = tx.by, pz = tx.bz;
    if (!blockIsReplaceable(trueBlockAt(tx.bx, tx.by, tx.bz))) {
        switch (tx.face) {
            case 0: py--; break; case 1: py++; break; case 2: pz--; break;
            case 3: pz++; break; case 4: px--; break; case 5: px++; break; default: break;
        }
    }

    if (!gm::canBuild(state.gameMode)) { std::cout << "[Bedrock] Rejected placement -- not allowed in " << gm::name(state.gameMode) << " mode\n"; revert(state, px, py, pz); return; }
    if (!withinReach(state, tx.bx, tx.by, tx.bz)) { std::cout << "[Bedrock] Rejected placement -- out of reach\n"; revert(state, px, py, pz); return; }
    if (py < -64 || py > 319)         { revert(state, px, py, pz); return; }
    if (!blockIsReplaceable(trueBlockAt(px, py, pz))) { revert(state, px, py, pz); return; }
    // Vanilla survival rules: plants need dirt, torches/ladders need a solid face, rails need ground, ...
    if (!blockCanSurviveAt(name, px, py, pz, tx.face)) {
        std::cout << "[Bedrock] Rejected placement of " << name << " at (" << px << ", " << py << ", " << pz << ") -- nothing valid to support it\n";
        revert(state, px, py, pz);
        return;
    }

    PlaceContext ctx;
    ctx.face = tx.face; ctx.cx = std::fmin(std::fmax(tx.clickX, 0.0f), 1.0f); ctx.cy = std::fmin(std::fmax(tx.clickY, 0.0f), 1.0f);
    ctx.cz = std::fmin(std::fmax(tx.clickZ, 0.0f), 1.0f);
    ctx.yaw = state.yaw; ctx.pitch = state.pitch;
    const int32_t hash = orientedBlockHash(name, itemHash, ctx);

    // Do not wall the player into themselves (standing AABB 0.6 x 1.8, eye height 1.62).
    if (!blockIsPassable(name)) {
        const float fy = state.posY - 1.62f;
        const bool overlap = state.posX + 0.29f > px && state.posX - 0.29f < px + 1 &&
                             state.posZ + 0.29f > pz && state.posZ - 0.29f < pz + 1 &&
                             fy + 1.79f > py && fy + 0.01f < py + 1;
        if (overlap && !gm::isCreative(state.gameMode)) { revert(state, px, py, pz); return; }
        if (overlap && gm::isCreative(state.gameMode) && py == (int32_t)floorf(fy)) { revert(state, px, py, pz); return; }

        // Never place a block inside ANOTHER player either (same standing box).
        bool blocksOther = false;
        forEachClient([&](ClientState& o) {
            if (&o == &state || !o.spawned || o.gameMode == gm::Spectator) return;
            const float ofy = o.posY - 1.62f;
            if (o.posX + 0.29f > px && o.posX - 0.29f < px + 1 && o.posZ + 0.29f > pz && o.posZ - 0.29f < pz + 1 &&
                ofy + 1.79f > py && ofy + 0.01f < py + 1) blocksOther = true;
        });
        if (blocksOther) { std::cout << "[Bedrock] Rejected placement -- another player is standing there\n"; revert(state, px, py, pz); return; }
    }

    recordBlockEdit(px, py, pz, name, hash);
    broadcastUpdateBlock(px, py, pz, hash);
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
