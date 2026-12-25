#include "../Server/ToolRules.h"
#include "Equipment.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "InventoryContentPacket.h"
#include "ItemStackIO.h"
#include "../../LBNet/Server/Server.h"
#include <cstdlib>
#include <cstring>
#include <iostream>

static bool endsWith(const string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

int armorSlotForItem(const string& full) {
    string n = full.rfind("minecraft:", 0) == 0 ? full.substr(10) : full;
    if (endsWith(n, "_helmet") || n == "turtle_helmet" || n == "carved_pumpkin" || endsWith(n, "_skull") ||
        endsWith(n, "_head") || n == "creeper_head" || n == "piglin_head" || n == "dragon_head") return 0;
    if (endsWith(n, "_chestplate") || n == "elytra") return 1;
    if (endsWith(n, "_leggings")) return 2;
    if (endsWith(n, "_boots")) return 3;
    return -1;
}

static void appendItem(vector<uint8_t>& p, const ClientState::ItemStackSlot& s) {
    if (s.count > 0) writeStackDescriptor(p, s); else writeEmptyStackDescriptor(p);
}

void broadcastEquipment(ClientState& me) {
    const char* e = getenv("LB_EQUIP_BROADCAST");
    if (e && atoi(e) == 0) return;
    if (me.entityId == 0) return;

    const uint8_t sel = me.selectedHotbarSlot < 9 ? me.selectedHotbarSlot : 0;
    vector<uint8_t> held;                       // MobEquipment (31)
    writeVarInt(held, 31);
    writeVarInt64(held, (uint64_t)me.entityId);
    appendItem(held, me.mainInventory[sel]);
    writeUByte(held, sel);                      // inventory slot
    writeUByte(held, sel);                      // hotbar slot
    writeUByte(held, 0);                        // window id

    vector<uint8_t> armor;                      // MobArmorEquipment (32): helmet, chest, legs, boots, body
    writeVarInt(armor, 32);
    writeVarInt64(armor, (uint64_t)me.entityId);
    for (int i = 0; i < 4; i++) appendItem(armor, me.armorItems[i]);
    writeEmptyStackDescriptor(armor);           // body armor slot (horse/wolf armor) -- none for players

    ClientState* self = &me;
    DimensionScope scope(me.dimension);
    forEachViewer([&](ClientState& c) {
        if (&c == self || !c.spawned) return;
        queueGamePacket(c, held);
        queueGamePacket(c, armor);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

bool equipArmorFromHotbar(int sock, sockaddr_in clientAddr, ClientState& state, uint8_t hotbarSlot) {
    if (hotbarSlot >= 9) return false;
    ClientState::ItemStackSlot& hand = state.mainInventory[hotbarSlot];
    if (hand.count == 0) return false;
    int a = armorSlotForItem(hand.name);
    if (a < 0) return false;
    ClientState::ItemStackSlot& worn = state.armorItems[a];

    if (state.gameMode != 1 && worn.count && toolrules::enchantLevel(worn, 27) > 0) return true;   // Curse of Binding
    std::swap(hand, worn);
    hand.stackNetworkId = hand.count ? state.nextStackNetworkId++ : 0;
    worn.stackNetworkId = worn.count ? state.nextStackNetworkId++ : 0;
    sendInventorySlot(sock, clientAddr, state, InventoryWindowId::Inventory, hotbarSlot, hand);
    sendInventorySlot(sock, clientAddr, state, InventoryWindowId::Armor, (uint32_t)a, worn);
    broadcastEquipment(state);
    std::cout << "[Bedrock] Equipped " << worn.name << " in armor slot " << a << "\n";
    return true;
}
