#pragma once
#include "../../LBNet/Server/Clients.h"

// Moves a spawned player to `dimension` with feet at x,y,z. `respawn`: the move is a respawn after
// death. False if the player is not in the world or is already in that dimension.
bool changeDimension(ClientState& state, int dimension, float x, float feetY, float z, bool respawn = false);

// The operator commands: picks the arrival point (the remembered Overworld spot, or a safe Nether one).
bool switchDimension(ClientState& state, int dimension);

// Called with every position the client sends: a player below the bottom of the world is sent back to the
// world spawn (through the Overworld if need be), at full health. True if it did.
bool rescueFromVoid(int sock, sockaddr_in clientAddr, ClientState& state);
