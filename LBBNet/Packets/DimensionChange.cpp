#include "../World/ExperienceOrbs.h"
#include "../World/Projectiles.h"
#include "../Server/Survival.h"
#include "DimensionChange.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "LevelChunkPacket.h"
#include "Multiplayer.h"
#include "PlayStatusPacket.h"
#include "../Server/PlayerData.h"
#include "../World/DimensionArrival.h"
#include "../World/ItemEntities.h"
#include "RespawnPacket.h"
#include "UpdateAttributesPacket.h"
#include "../World/MapEntities.h"
#include "../World/Mobs.h"
#include "../World/SpawnPoint.h"
#include "../../LBNet/Server/Server.h"
#include <iostream>

using namespace std;

bool changeDimension(ClientState& s, int dimension, float x, float feetY, float z, bool respawn) {
    dimension = validDimension(dimension);
    if (!s.spawned || s.dimension == dimension) return false;

    if (s.dimension == kOverworld && !respawn) {
        s.hasReturn = true;
        s.returnX = s.posX; s.returnY = s.posY - 1.62f; s.returnZ = s.posZ;
    }
    hideFromDimension(s);
    s.dimension = dimension;
    s.posX = x; s.posY = feetY + 1.62f; s.posZ = z;
    s.deltaX = s.deltaY = s.deltaZ = 0;
    s.isBreakingBlock = false;
    s.sentChunks.clear();
    s.publisherUpdateSent = false;
    s.receivedAuthInput = true;
    s.dimensionPending = true;
    s.dimensionPendingInputs = 0;
    forgetItemViewer(s.entityId);
    orbs::forgetViewer(s.entityId);
    projectiles::forgetViewer(s.entityId);
    s.effectsSynced = false;
    survival::onTeleport(s);
    forgetMapEntityViewer(s.entityId);
    mobs::forgetViewer(s.entityId);

    vector<uint8_t> p;
    writeVarInt(p, 61);                 // ChangeDimension
    writeZigZag32(p, dimension);
    writeFloat(p, x); writeFloat(p, s.posY); writeFloat(p, z);
    writeBool(p, respawn);
    writeBool(p, false);                // loading screen id: none
    queueGamePacket(s, p);
    flushGamePackets(serverSocket, s.addr, s);

    // The loading screen only ends once the terrain is there, so send the whole radius now.
    DimensionScope scope(dimension);
    const int side = 2 * kSentChunkRadius + 1;
    for (int i = 0; i < (side * side + 3) / 4; i++) streamChunksAround(serverSocket, s.addr, s);
    sendPlayStatus(serverSocket, s.addr, s, PlayStatusType::PlayerSpawn);
    showInDimension(s);
    flushGamePackets(serverSocket, s.addr, s);
    savePlayerData(s);
    cout << "[Dimension] " << s.displayName << " is now in the " << dimensionName(dimension) << " at (" << x << ", " << feetY
         << ", " << z << ")\n";
    return true;
}

bool switchDimension(ClientState& s, int dimension) {
    if (!s.spawned || s.dimension == validDimension(dimension)) return false;
    float x, y, z;
    if (dimension == kNether) findNetherArrival(s.posX, s.posZ, x, y, z);
    else if (dimension == kEnd) prepareEndArrival(x, y, z);
    else if (s.hasReturn) { x = s.returnX; y = s.returnY; z = s.returnZ; }
    else worldSpawnFeet(x, y, z);
    return changeDimension(s, dimension, x, y, z);
}

bool rescueFromVoid(int sock, sockaddr_in clientAddr, ClientState& s) {
    if (!s.spawned || s.dimensionPending || !fellIntoVoid(s.posY - 1.62f)) return false;
    float x, y, z;
    worldSpawnFeet(x, y, z);
    if (survival::canTakeDamage(s)) {          // survival rules apply: the void hurts (and kills), the respawn does the rest
        survival::hurt(s, survival::Cause::Void, 4.0f);
        return true;
    }
    cout << "[Dimension] " << s.displayName << " fell out of the " << dimensionName(s.dimension) << "; back to the spawn\n";
    survival::fullHeal(s);
    if (s.dimension != kOverworld) return changeDimension(s, kOverworld, x, y, z, true);
    // Overworld: the usual respawn exchange moves the client; until it has arrived its old positions are ignored.
    handleRespawnRequest(sock, clientAddr, s);
    s.posX = x; s.posY = y + 1.62f; s.posZ = z;
    s.deltaX = s.deltaY = s.deltaZ = 0;
    s.dimensionPending = true;
    s.dimensionPendingInputs = 0;
    return true;
}
