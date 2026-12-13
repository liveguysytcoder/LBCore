#pragma once
#include "../../LBNet/Platform.h"
#include <vector>
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Inventory-related client actions beyond opening the screen and moving items.

// MobEquipment (id 31 / 0x1F): the player selected a hotbar slot (scroll wheel / number keys).
// The server records it so it knows which stack is "in hand".
void handleMobEquipment(ClientState& state, const vector<uint8_t>& data);

// BlockPickRequest (id 34 / 0x22): middle-click on a block.
//   creative: the block's item is put into your hand (or the hotbar slot that already holds it is selected)
//   other modes: only selects a hotbar slot that already holds the item
void handleBlockPickRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                            const vector<uint8_t>& data, size_t offset);

// PlayerHotbar (id 48): tells the client to switch to a hotbar slot.
void sendHotbarSelect(int sock, sockaddr_in clientAddr, ClientState& state, uint8_t slot);

// Survival block placement uses up one item from the selected hotbar slot and resyncs that slot.
// `placedItemName` must match what the server believes is in hand, otherwise nothing is changed.
void consumeHeldItem(int sock, sockaddr_in clientAddr, ClientState& state, const string& placedItemName);
