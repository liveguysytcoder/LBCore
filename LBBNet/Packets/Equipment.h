#pragma once
#include <string>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Which armor slot an item belongs in: 0 helmet, 1 chestplate, 2 leggings, 3 boots; -1 if it is not wearable armor.
int armorSlotForItem(const string& itemName);

// Tells every OTHER spawned player what this player is holding / wearing (MobEquipment + MobArmorEquipment),
// so they can see it. Set LB_EQUIP_BROADCAST=0 to disable.
void broadcastEquipment(ClientState& state);

// Right-click equip: swaps the armor piece in `hotbarSlot` with whatever is worn in its armor slot, resyncs both
// slots to the client and broadcasts. Returns true if the item was armor and got equipped.
bool equipArmorFromHotbar(int sock, sockaddr_in clientAddr, ClientState& state, uint8_t hotbarSlot);
