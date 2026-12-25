#include "../World/ImportedWorld.h"
#include "../World/SpawnPoint.h"
#include "Multiplayer.h"
#include "GameMode.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "PlayerListPacket.h"
#include "TextPacket.h"
#include "LevelChunkPacket.h"
#include "NetworkChunkPublisherUpdatePacket.h"
#include "../../LBNet/Server/Server.h"
#include "../Server/Permissions.h"
#include "../Server/Protection.h"
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <iostream>

using namespace std;

namespace {

// Position to show for a player: their last PlayerAuthInput position, or the
// world spawn until the first input arrives.
void playerPosition(const ClientState& s, float& x, float& y, float& z) {
    if (s.receivedAuthInput) { x = s.posX; y = s.posY; z = s.posZ; }
    else {
        worldSpawnFeet(x, y, z);   // level.dat's spawn (or the nearest safe spot)
        y += 1.62f;                // eye position
    }
}

// Empty ItemInstance, byte-for-byte the same encoding InventoryContentPacket
// already uses for empty slots (proven against a real 26.51 client).
void writeEmptyItemInstance(vector<uint8_t>& p) {
    writeShort(p, 0);     // network id (air)
    writeUShort(p, 0);    // count
    writeVarInt(p, 0);    // metadata
    writeBool(p, false);  // has stack network id
    writeVarInt(p, 0);    // block runtime id
    vector<uint8_t> extra;
    writeUShort(extra, 0); // no NBT
    writeInt(extra, 0);    // can place on
    writeInt(extra, 0);    // can destroy
    writeVarInt(p, (uint32_t)extra.size());
    p.insert(p.end(), extra.begin(), extra.end());
}

// ---- pose (sneak / sprint) as entity metadata --------------------------------------
// Entity metadata key 0 is the Flags bitset (type Int64, zigzag varint). Flag bit
// numbers are positions in that bitset: 1 = sneaking, 3 = sprinting.
constexpr int kFlagSneaking = 1;
constexpr int kFlagSprinting = 3;
constexpr int kFlagOnFire = 0;

int64_t poseFlagsOf(const ClientState& s) {
    int64_t f = 0;
    if (s.isSneaking)  f |= (int64_t)1 << kFlagSneaking;
    if (s.isSprinting) f |= (int64_t)1 << kFlagSprinting;
    if (s.vit.fireTicks > 0) f |= (int64_t)1 << kFlagOnFire;
    for (const auto& e : s.effects) if (e.id == 14) f |= (int64_t)1 << 5;   // invisibility
    return f;
}

// Metadata dictionary for AddPlayer: omitted entirely while the player does nothing special.
void writePoseMetadata(vector<uint8_t>& p, int64_t flags) {
    if (flags == 0) { writeVarInt(p, 0); return; }
    writeVarInt(p, 1);          // entries
    writeVarInt(p, 0);          // key: Flags
    writeVarInt(p, 7);          // type: Int64
    writeZigZag64(p, flags);
}

// Same AbilityData UpdateAbilities sends (UpdateAbilitiesPacket.cpp), for the player `s`.
void writeAbilityData(vector<uint8_t>& p, const ClientState& s) {
    writeInt64(p, s.entityId);
    writeUByte(p, perm::wirePermissionLevel(s));       // permission level: member / operator
    writeUByte(p, perm::wireCommandPermission(s));     // command permission: normal / game directors
    writeVarInt(p, 1);           // layers
    writeUShort(p, 1);           // base layer
    writeUInt(p, gm::allowedAbilities(s.gameMode, s.isOperator));   // abilities allowed
    writeUInt(p, protect::enabledAbilities(s));   // abilities enabled (lobby protection applied)
    writeFloat(p, 0.05f);        // fly speed
    writeFloat(p, 0.05f);        // vertical fly speed
    writeFloat(p, 0.1f);         // walk speed
}

vector<uint8_t> buildAddPlayer(const ClientState& s) {
    vector<uint8_t> p;
    writeVarInt(p, 12); // AddPlayer
    writePlayerUuid(p, s.identityUUID);
    writeString(p, s.displayName);
    writeVarInt64(p, (uint64_t)s.entityId);     // runtime id
    writeString(p, "");                          // platform chat id
    float x, y, z; playerPosition(s, x, y, z);
    writeFloat(p, x); writeFloat(p, y); writeFloat(p, z);   // position
    writeFloat(p, 0.0f); writeFloat(p, 0.0f); writeFloat(p, 0.0f); // velocity
    writeFloat(p, s.pitch); writeFloat(p, s.yaw); writeFloat(p, s.headYaw);
    writeEmptyItemInstance(p);                   // held item
    writeZigZag32(p, s.gameMode);                // game type: this player's own mode
    writePoseMetadata(p, poseFlagsOf(s));        // entity metadata: sneaking / sprinting state
    writeVarInt(p, 0);                           // entity properties: 0 integer props
    writeVarInt(p, 0);                           // entity properties: 0 float props
    writeAbilityData(p, s);
    writeVarInt(p, 0);                           // entity links
    writeBool(p, false);                         // passenger block data: absent (NEW in 2225)
    writeString(p, "");                          // device id
    writeInt(p, -1);                             // build platform (unknown)
    return p;
}

vector<uint8_t> buildMovePlayer(const ClientState& s) {
    vector<uint8_t> p;
    writeVarInt(p, 19); // MovePlayer
    writeVarInt64(p, (uint64_t)s.entityId);
    float x, y, z; playerPosition(s, x, y, z);
    writeFloat(p, x); writeFloat(p, y); writeFloat(p, z);
    writeFloat(p, s.pitch); writeFloat(p, s.yaw); writeFloat(p, s.headYaw);
    writeUByte(p, 0);                            // mode: normal
    writeBool(p, fabsf(s.deltaY) < 0.01f);       // on ground (approximation from vertical delta)
    writeVarInt64(p, 0);                         // ridden runtime id: none
    writeBool(p, false);                         // teleport data: absent
    writeVarInt64(p, s.lastAuthInputTick);       // tick
    return p;
}

void queueTranslatedMessage(ClientState& to, const char* key, const string& playerName) {
    vector<uint8_t> p;
    writeVarInt(p, 9);          // Text
    writeBool(p, true);         // needs translation
    writeUByte(p, 2);           // category: message with parameters
    writeUByte(p, 2);           // type: translation
    writeString(p, key);
    writeVarInt(p, 1);          // parameters
    writeString(p, playerName);
    writeBool(p, false);        // queue? -- NEW in protocol 2259 (trailing bool of the translate/popup body)
    writeString(p, "");         // xuid
    writeString(p, "");         // platform chat id
    writeBool(p, false);        // no filtered message
    queueGamePacket(to, p);
}

struct HookInstaller {
    HookInstaller() { g_onClientRemoved = &broadcastPlayerLeft; }
} g_hookInstaller;

} // namespace

void announcePlayerJoined(ClientState& joining) {
    joining.spawned = true;
    joining.lastChunkX = 0;
    joining.lastChunkZ = 0;

    int others = 0;
    forEachClient([&](ClientState& other) {
        if (&other == &joining || !other.spawned) return;
        others++;
        // Existing player -> joining player (queued; caller flushes the batch).
        const bool sameDimension = other.dimension == joining.dimension;
        sendPlayerListAddOf(joining, other, other.entityId);
        if (sameDimension) queueGamePacket(joining, buildAddPlayer(other));
        // Joining player -> existing player (sent now).
        sendPlayerListAddOf(other, joining, joining.entityId);
        if (sameDimension) queueGamePacket(other, buildAddPlayer(joining));
        sendJoinMessage(serverSocket, other.addr, other, joining.displayName);
        flushGamePackets(serverSocket, other.addr, other);
    });
    cout << "[Join] " << joining.displayName << " joined the game\n";
    cout << "[Multiplayer] " << joining.displayName << " spawned (entity id "
         << joining.entityId << "), introduced to " << others << " other player(s)\n";
}

void broadcastPlayerLeft(ClientState& leaving) {
    vector<uint8_t> remove;
    writeVarInt(remove, 14); // RemoveActor
    writeZigZag64(remove, leaving.entityId);

    int notified = 0;
    forEachClient([&](ClientState& c) {
        if (&c == &leaving || !c.spawned) return;
        queueGamePacket(c, remove);
        sendPlayerListRemove(c, leaving);
        queueTranslatedMessage(c, "%multiplayer.player.left", leaving.displayName);
        flushGamePackets(serverSocket, c.addr, c);
        notified++;
    });
    cout << "[Leave] " << leaving.displayName << " left the game\n";
    cout << "[Multiplayer] " << leaving.displayName << " left, notified " << notified << " player(s)\n";
}

void broadcastPoseIfChanged(ClientState& s) {
    DimensionScope scope(s.dimension);
    if (!s.spawned) return;
    const int64_t flags = poseFlagsOf(s);
    if (flags == s.lastPoseFlags) return;
    s.lastPoseFlags = flags;

    vector<uint8_t> p;
    writeVarInt(p, 39);                          // SetActorData / SetEntityData
    writeVarInt64(p, (uint64_t)s.entityId);      // the id every OTHER client knows this player by
    writeVarInt(p, 1);                           // metadata: 1 entry (always sent, even when 0, so "stop" is seen)
    writeVarInt(p, 0);                           //   key: Flags
    writeVarInt(p, 7);                           //   type: Int64
    writeZigZag64(p, flags);
    writeVarInt(p, 0);                           // int properties
    writeVarInt(p, 0);                           // float properties
    writeVarInt64(p, s.lastAuthInputTick);       // tick
    forEachViewer([&](ClientState& other) {
        if (&other == &s || !other.spawned) return;
        queueGamePacket(other, p);
        flushGamePackets(serverSocket, other.addr, other);
    });
}

void broadcastMovement(ClientState& mover) {
    DimensionScope scope(mover.dimension);
    if (!mover.spawned) return;
    vector<uint8_t> pk = buildMovePlayer(mover);
    forEachViewer([&](ClientState& c) {
        if (&c == &mover || !c.spawned) return;
        queueGamePacket(c, pk);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void streamChunksAround(int sock, sockaddr_in addr, ClientState& state) {
    if (!state.spawned || !state.receivedAuthInput) return;

    int32_t cx = (int32_t)floorf(state.posX / 16.0f);
    int32_t cz = (int32_t)floorf(state.posZ / 16.0f);
    const bool crossedChunk = !state.publisherUpdateSent || cx != state.lastChunkX || cz != state.lastChunkZ;

    const int32_t R = kSentChunkRadius;

    // NetworkChunkPublisherUpdate: sent only when the tracked chunk
    // position changes -- confirmed directly against Dragonfly's real
    // sendChunks() (server/session/session.go): it calls
    // chunkLoader.Move(tx, pos) and only writes the packet "if
    // s.chunkLoader.pos() != before" -- not on a timer. The very first
    // call always counts as a change (publisherUpdateSent starts false),
    // matching Dragonfly's own loader starting with an unset position.
    if (crossedChunk) {
        state.lastChunkX = cx;
        state.lastChunkZ = cz;
        state.publisherUpdateSent = true;

        sendNetworkChunkPublisherUpdate(sock, addr, state,
                                        (int32_t)floorf(state.posX),
                                        (int32_t)floorf(state.posY),
                                        (int32_t)floorf(state.posZ),
                                        R * 16);

        // Unload chunks that fell outside the window around the new
        // position (still fine to do eagerly; Dragonfly's own
        // Loader.Move() does this synchronously too, via evictUnused()).
        for (auto it = state.sentChunks.begin(); it != state.sentChunks.end(); ) {
            int32_t dx = it->first - cx, dz = it->second - cz;
            if (dx < -R || dx > R || dz < -R || dz > R) it = state.sentChunks.erase(it);
            else ++it;
        }
    }

    // Tick-paced chunk delivery: confirmed directly against Dragonfly's
    // real sendChunks(), which caps chunk loading to at most 4 NEW chunks
    // per call ("toLoad := ...; if toLoad > 4 { toLoad = 4 }"), and is
    // itself called from a 20-times-per-second ticker
    // ("time.NewTicker(time.Second / 20)") for the whole lifetime of the
    // session -- not a one-time burst at spawn. This project has no
    // real timer thread (its main loop only advances when a UDP packet
    // arrives), so PlayerAuthInput -- which a connected real client sends
    // at very close to that same 20/sec rate -- is used as the closest
    // available equivalent tick source. The result is the same shape:
    // roughly 4 chunks land every ~50ms until the full radius is filled,
    // instead of dozens/scores of chunks arriving compressed together in
    // one packet.
    constexpr int kChunksPerTick = 4;

    vector<pair<int32_t, int32_t>> missing;
    missing.reserve((2 * R + 1) * (2 * R + 1));
    for (int32_t dz = -R; dz <= R; dz++) {
        for (int32_t dx = -R; dx <= R; dx++) {
            pair<int32_t, int32_t> coord{cx + dx, cz + dz};
            if (!state.sentChunks.count(coord)) missing.push_back(coord);
        }
    }
    if (!missing.empty()) {
        // Nearest-to-player first, matching how a real client wants (and
        // Dragonfly's spiral load order approximates) the chunks it's
        // standing in/near to arrive before distant ones.
        sort(missing.begin(), missing.end(), [cx, cz](const auto& a, const auto& b) {
            int64_t da = (int64_t)(a.first - cx) * (a.first - cx) + (int64_t)(a.second - cz) * (a.second - cz);
            int64_t db = (int64_t)(b.first - cx) * (b.first - cx) + (int64_t)(b.second - cz) * (b.second - cz);
            return da < db;
        });
        int sent = 0;
        for (auto& coord : missing) {
            if (sent >= kChunksPerTick) break;
            sendLevelChunk(sock, addr, state, coord.first, coord.second);
            sent++;
        }
        flushGamePackets(sock, addr, state);
    }
}

void handleAnimate(ClientState& state, const vector<uint8_t>& data, size_t& offset) {
    uint8_t action = readUByte(data, offset);
    (void)readVarInt64(data, offset);           // sender's own runtime id (always 1 in its own view)
    float dataF = readFloat(data, offset);
    bool hasSwing = readBool(data, offset);
    string swing;
    if (hasSwing) swing = readString(data, offset);
    // NEW in 2225: trailing Hand (0 = main hand, 1 = off hand).
    uint8_t hand = (offset < data.size()) ? readUByte(data, offset) : 0;

    if (!state.spawned || action != 1) return;   // only arm swings are forwarded

    vector<uint8_t> p;
    writeVarInt(p, 44); // Animate
    writeUByte(p, action);
    writeVarInt64(p, (uint64_t)state.entityId);
    writeFloat(p, dataF);
    writeBool(p, hasSwing);
    if (hasSwing) writeString(p, swing);
    writeUByte(p, hand);                         // Hand (NEW in 2225)

    DimensionScope scope(state.dimension);
    forEachViewer([&](ClientState& c) {
        if (&c == &state || !c.spawned) return;
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void hideFromDimension(ClientState& mover) {
    DimensionScope scope(mover.dimension);
    vector<uint8_t> remove;
    writeVarInt(remove, 14); // RemoveActor
    writeZigZag64(remove, mover.entityId);
    forEachViewer([&](ClientState& c) {
        if (&c == &mover || !c.spawned) return;
        queueGamePacket(c, remove);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

void showInDimension(ClientState& mover) {
    DimensionScope scope(mover.dimension);
    forEachViewer([&](ClientState& c) {
        if (&c == &mover || !c.spawned) return;
        queueGamePacket(mover, buildAddPlayer(c));
        queueGamePacket(c, buildAddPlayer(mover));
        flushGamePackets(serverSocket, c.addr, c);
    });
}
