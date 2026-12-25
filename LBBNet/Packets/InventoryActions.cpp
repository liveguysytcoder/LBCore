#include "../Server/RangedUse.h"
#include "InventoryActions.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "InventoryContentPacket.h"
#include "CreativeItemData.h"
#include "ItemStackIO.h"
#include "ReachCheck.h"
#include "GameMode.h"
#include "../World/WorldEdits.h"
#include <iostream>
#include <cstdio>

using namespace std;

void handleMobEquipment(ClientState& state, const vector<uint8_t>& data) {
    // MobEquipmentPacketPayload: Runtime Id, Item (stack descriptor), Inventory Slot u8,
    // Hotbar Slot u8, Window Id u8. The item in the middle is variable length, but the three
    // bytes at the very end are fixed, and the packet was already sliced to its own length,
    // so read them from the end instead of decoding the item.
    if (data.size() < 4) return;
    // Diagnostic: the first few MobEquipment packets are real client-built NetworkItemStackDescriptors; their bytes
    // show the exact item layout this client uses (to compare with what the server writes).
    static int logged = 0;
    if (logged < 8) {
        logged++;
        cout << "[Inventory] MobEquipment bytes (" << logged << "/8, " << data.size() << " total):";
        for (size_t i = 0; i < data.size() && i < 80; i++) { char b[4]; snprintf(b, sizeof b, " %02x", data[i]); cout << b; }
        cout << "\n";
    }
    const uint8_t windowId = data[data.size() - 1];
    const uint8_t hotbarSlot = data[data.size() - 2];
    if (windowId != 0 || hotbarSlot > 8) return; // only the player's own hotbar
    if (state.selectedHotbarSlot != hotbarSlot) rangedUse::cancelDraw(state);
    state.selectedHotbarSlot = hotbarSlot;
}

void sendHotbarSelect(int sock, sockaddr_in clientAddr, ClientState& state, uint8_t slot) {
    vector<uint8_t> packet;
    writeVarInt(packet, 48);        // packet id: PlayerHotbar
    writeVarInt(packet, slot);      // Selected Hotbar Slot
    writeUByte(packet, 0);          // Container Id: the player inventory window
    writeBool(packet, true);        // Should Select Slot
    queueGamePacket(state, packet);
    flushGamePackets(sock, clientAddr, state);
    state.selectedHotbarSlot = slot;
}

void handleBlockPickRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                            const vector<uint8_t>& data, size_t offset) {
    int32_t x = readZigZag32(data, offset);
    int32_t y = readZigZag32(data, offset);
    int32_t z = readZigZag32(data, offset);
    // (then: bool Add Block Actor Data, u8 Max Hotbar Slot -- not needed)

    if (!withinReach(state, x, y, z)) return;
    const string blockName = trueBlockAt(x, y, z);
    const CreativeItemDef* def = creativeItemByBlockHash(trueBlockHashAt(x, y, z)); // exact variant first
    if (!def) def = creativeItemByName(blockName);
    if (!def) {
        cout << "[Bedrock] BlockPick: " << blockName << " has no creative item -- ignored\n";
        return;
    }

    // Already carrying it in the hotbar? Just switch to that slot.
    for (uint8_t i = 0; i < 9; i++) {
        const auto& it = state.mainInventory[i];
        if (it.count > 0 && it.name == def->name && it.aux == def->aux && it.blockRuntimeId == def->blockRuntimeId) {
            sendHotbarSelect(sock, clientAddr, state, i);
            return;
        }
    }
    if (!gm::isCreative(state.gameMode)) return; // only creative players may conjure the item

    // Put it in the selected slot if that is empty, else the first empty hotbar slot, else replace the selected one.
    uint8_t target = state.selectedHotbarSlot < 9 ? state.selectedHotbarSlot : 0;
    if (state.mainInventory[target].count > 0) {
        for (uint8_t i = 0; i < 9; i++) if (state.mainInventory[i].count == 0) { target = i; break; }
    }
    ClientState::ItemStackSlot& slot = state.mainInventory[target];
    slot.name = def->name;
    slot.aux = def->aux;
    slot.blockRuntimeId = def->blockRuntimeId;
    slot.nbt.assign(reinterpret_cast<const char*>(kCreativeNbtBlob + def->nbtOffset), def->nbtLen);
    slot.count = maxStackSize(def->name);
    slot.stackNetworkId = state.nextStackNetworkId++;

    sendInventorySlot(sock, clientAddr, state, InventoryWindowId::Inventory, target, slot);
    sendHotbarSelect(sock, clientAddr, state, target);
    cout << "[Bedrock] BlockPick: gave " << def->name << " in hotbar slot " << (int)target << "\n";
}

void consumeHeldItem(int sock, sockaddr_in clientAddr, ClientState& state, const string& placedItemName) {
    if (gm::isCreative(state.gameMode)) return; // creative never uses items up
    const uint8_t sel = state.selectedHotbarSlot < 9 ? state.selectedHotbarSlot : 0;
    ClientState::ItemStackSlot& slot = state.mainInventory[sel];
    if (slot.count == 0 || slot.name != placedItemName) return; // server and client disagree -- leave it alone

    slot.count--;
    if (slot.count == 0) clearSlot(slot);
    slot.stackNetworkId = slot.count == 0 ? 0 : state.nextStackNetworkId++;
    sendInventorySlot(sock, clientAddr, state, InventoryWindowId::Inventory, sel, slot);
}
