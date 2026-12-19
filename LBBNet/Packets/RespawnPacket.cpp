#include "../Server/Survival.h"
#include "RespawnPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "Multiplayer.h"
#include "DimensionChange.h"
#include "UpdateAttributesPacket.h"
#include "../World/SpawnPoint.h"
#include <iostream>
#include <stdexcept>

using namespace std;

namespace {

constexpr uint8_t kStateSearching = 0;     // server -> client
constexpr uint8_t kStateReady = 1;         // server -> client
constexpr uint8_t kStateClientReady = 2;   // client -> server
constexpr uint64_t kSelfRuntimeId = 1;     // the id StartGame gave this player

void queueRespawn(ClientState& state, uint8_t respawnState, float x, float eyeY, float z) {
    vector<uint8_t> p;
    writeVarInt(p, 45);                    // Respawn
    writeFloat(p, x);
    writeFloat(p, eyeY);
    writeFloat(p, z);
    writeUByte(p, respawnState);
    writeVarInt64(p, kSelfRuntimeId);
    queueGamePacket(state, p);
}

}  // namespace

void handleRespawnRequest(int sock, sockaddr_in clientAddr, ClientState& state) {
    if (!state.spawned) {
        cout << "[Respawn] Respawn requested before the player finished spawning; ignoring\n";
        return;
    }
    float x, y, z;
    worldSpawnFeet(x, y, z);
    cout << "[Respawn] " << state.displayName << " asked to respawn -> world spawn (" << x << ", " << y << ", " << z << ")\n";
    queueRespawn(state, kStateSearching, x, y + 1.62f, z);
    queueRespawn(state, kStateReady, x, y + 1.62f, z);
    flushGamePackets(sock, clientAddr, state);
}

void handleRespawnPacket(int sock, sockaddr_in clientAddr, ClientState& state,
                         const vector<uint8_t>& data, size_t offset) {
    uint8_t respawnState = 0;
    try {
        (void)readFloat(data, offset); (void)readFloat(data, offset); (void)readFloat(data, offset);   // position: ours decides
        respawnState = readUByte(data, offset);
        (void)readVarInt64(data, offset);                                                           // runtime id
    } catch (const exception& e) {
        cout << "[Respawn] Could not read the client's Respawn packet (" << e.what() << "); ignoring it\n";
        return;
    }
    if (respawnState != kStateClientReady) {
        cout << "[Respawn] Client sent Respawn with unexpected state " << int(respawnState) << "; ignoring it\n";
        return;
    }
    if (!state.spawned) {
        cout << "[Respawn] ClientReady before the player finished spawning; ignoring\n";
        return;
    }

    float x, y, z;
    worldSpawnFeet(x, y, z);
    const bool wasDead = state.vit.dead;
    if (state.dimension != kOverworld) {   // without beds or anchors, dying anywhere leads back to the Overworld spawn
        if (wasDead) survival::revive(state);
        changeDimension(state, kOverworld, x, y, z, true);
        return;
    }
    if (wasDead) hideFromDimension(state);            // the others saw it die
    state.posX = x; state.posY = y + 1.62f; state.posZ = z;   // PlayerAuthInput positions are eye positions
    state.receivedAuthInput = true;
    if (wasDead) survival::revive(state);                // a player back from the death screen is at full health
    survival::onTeleport(state);
    flushGamePackets(sock, clientAddr, state);
    streamChunksAround(sock, clientAddr, state);
    if (wasDead) showInDimension(state);
    broadcastMovement(state);
    cout << "[Respawn] " << state.displayName << " respawned at (" << x << ", " << y << ", " << z << ")\n";
}
