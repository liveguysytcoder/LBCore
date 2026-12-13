#pragma once
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Handles ItemStackRequest (147 / 0x93) -- every inventory-slot move the
// client makes once server-authoritative-inventory item stack network IDs
// are in use, including the "take an item out of the creative menu" flow
// this project needs. Implements the action types that actually occur
// during ordinary creative-mode inventory use (Take, Place, Swap, Drop,
// Destroy, Consume, Create, CraftCreative, MineBlock) and responds with
// ItemStackResponse so the client's own UI reflects the server's view of
// each touched slot. See ItemStackRequestPacket.cpp's header comment for
// what's deliberately NOT covered (real crafting-table/anvil/loom/
// grindstone/beacon/lab-table recipes) and why that's a safe thing to
// leave out for now rather than guess at.
void handleItemStackRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                             const vector<uint8_t>& data, size_t offset);

// Reads and answers ONE ItemStackRequest starting at `offset` (also used for the request embedded in PlayerAuthInput).
bool processItemStackRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                             const vector<uint8_t>& data, size_t& offset);
