#pragma once
#include "../../LBNet/Platform.h"
#include <vector>
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// ContainerOpen (id 46 / 0x2E) for the player's own inventory.
//
// With the server-authoritative inventory enabled (Enable Item Stack Net
// Manager = true in StartGame) the client does NOT open the inventory screen
// by itself when you press E. It sends Interact { action = OpenInventory (6) }
// and waits for the server to answer with ContainerOpen. If the server never
// answers (what the old code did: it only logged the Interact), the screen
// simply never appears.
//
// Layout (protocol 2225 / 1.27 docs, ContainerOpenPacketPayload):
//   uint8   Container Id        0   (CONTAINER_ID_INVENTORY)
//   uint8   Container Type      255 (ContainerType::INVENTORY == -1)
//   BlockPos Position           unused for the inventory -> 0,0,0
//   ActorUniqueID Target Actor  -1  (no target actor), zigzag varint64
void sendContainerOpenInventory(int sock, sockaddr_in clientAddr, ClientState& state);

// Handles the client's ContainerClose (id 47 / 0x2F), sent when the player
// closes the inventory (E / Esc). Layout: uint8 Container Id, uint8 Container
// Type, bool Server Initiated Close. A client-initiated close is acknowledged
// by echoing ContainerClose back (what real servers do), which lets the
// client finish closing the screen cleanly so it can be opened again.
void handleContainerClose(int sock, sockaddr_in clientAddr, ClientState& state,
                          const vector<uint8_t>& data, size_t& offset);
