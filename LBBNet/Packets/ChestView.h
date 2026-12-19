#pragma once
// Read-only view of a chest from the imported map.
#include "../../LBNet/Server/Clients.h"
#include <cstdint>

// Opens the chest at x,y,z for this player. False if there is no unchanged map chest there
// (the caller then handles the click as before). Items cannot be moved in or out.
bool openImportedChest(int sock, sockaddr_in clientAddr, ClientState& state, int32_t x, int32_t y, int32_t z);
