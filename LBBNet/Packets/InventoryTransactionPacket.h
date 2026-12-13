#pragma once
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Handles InventoryTransaction (30 / 0x1E). Real Bedrock clients still use
// this (not ItemStackRequest) for placing blocks and interacting with
// entities -- confirmed directly in gophertunnel's own doc comment on the
// packet: "The InventoryTransaction packet is still used for actions such
// as placing blocks and interacting with entities." This project only
// implements the UseItem/ClickBlock case (placing); UseItemOnEntity,
// ReleaseItem, Normal (crafting) and Mismatch transactions are parsed just
// enough to stay in sync with the rest of the packet, then ignored.
void handleInventoryTransaction(int sock, sockaddr_in clientAddr, ClientState& state,
                                 const vector<uint8_t>& data, size_t offset);
