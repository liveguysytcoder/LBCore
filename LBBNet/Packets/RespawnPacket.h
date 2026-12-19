#pragma once
#include <cstdint>
#include <vector>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Respawn (45 / 0x2D). Layout and flow as in gophertunnel's packet/respawn.go: Position (Vec3, the EYE
// position), State (u8), EntityRuntimeID (varuint64). The server sends State 0 (searching for spawn) and 1
// (ready to spawn) in response to the client's PlayerAction "Respawn"; the client answers with State 2
// (client ready to spawn), which completes the respawn.
//
// Where the player comes back: the world spawn from level.dat, or the nearest safe spot (SpawnPoint.h) --
// the same place new players join at.
//
// NOTE: LBCore does not track health or death yet, so nothing makes a client send these today. They are
// handled so that a respawn request is answered correctly instead of being ignored.

// The client pressed "Respawn" (PlayerAction type 7): tell it where it will respawn.
void handleRespawnRequest(int sock, sockaddr_in clientAddr, ClientState& state);

// The client's own Respawn packet; State 2 completes the respawn.
void handleRespawnPacket(int sock, sockaddr_in clientAddr, ClientState& state,
                         const vector<uint8_t>& data, size_t offset);
