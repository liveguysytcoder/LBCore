#include "PlayerInventory.h"
#include "CreativeItemData.h"
#include "Equipment.h"
#include "GamePacketSender.h"
#include "InventoryContentPacket.h"
#include "ItemLookup.h"
#include "ItemStackIO.h"
#include "../World/WorldEdits.h"
#include "Server.h"
#include <algorithm>
#include <cctype>

using namespace std;

bool resolveItemName(const string& userInput, int data, ResolvedItem& out) {
    string n = userInput;
    transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)tolower(c); });
    if (n.rfind("minecraft:", 0) != 0) {
        if (n.find(':') != string::npos) return false;      // other namespaces: not in this game
        n = "minecraft:" + n;
    }
    if (n == "minecraft:air" || itemIdForName(n) == 0) return false;

    out = ResolvedItem();
    out.name = n;
    if (const CreativeItemDef* d = creativeItemByName(n)) {
        out.aux = d->aux;
        out.blockRuntimeId = d->blockRuntimeId;
        if (d->nbtLen) out.nbt.assign(reinterpret_cast<const char*>(kCreativeNbtBlob + d->nbtOffset), d->nbtLen);
    } else if (isStatelessBlockItem(n)) {
        // A plain block that is not in the creative menu (bedrock, ...): placeable with its default state.
        out.blockRuntimeId = defaultBlockHash(n);
    }
    if (out.blockRuntimeId == 0 && data > 0) out.aux = (uint32_t)data;
    return true;
}

string prettyItemName(const string& itemName) {
    string s = itemName.rfind("minecraft:", 0) == 0 ? itemName.substr(10) : itemName;
    bool up = true;
    for (char& c : s) {
        if (c == '_') { c = ' '; up = true; }
        else if (up) { c = (char)toupper((unsigned char)c); up = false; }
    }
    return s;
}

int addItemToInventory(ClientState& s, const ResolvedItem& item, int count) {
    if (count <= 0) return 0;
    const uint16_t cap = maxStackSize(item.name);
    int remaining = count;

    ClientState::ItemStackSlot proto;
    proto.name = item.name; proto.aux = item.aux; proto.blockRuntimeId = item.blockRuntimeId; proto.nbt = item.nbt;

    // Pass 1: top up stacks that already hold this item. Pass 2: use empty slots.
    for (int pass = 0; pass < 2 && remaining > 0; pass++) {
        for (size_t i = 0; i < s.mainInventory.size() && remaining > 0; i++) {
            auto& slot = s.mainInventory[i];
            if (pass == 0) {
                if (slot.count == 0 || slot.count >= cap || !sameItem(slot, proto)) continue;
            } else {
                if (slot.count != 0) continue;
                slot.name = item.name; slot.aux = item.aux;
                slot.blockRuntimeId = item.blockRuntimeId; slot.nbt = item.nbt;
            }
            int add = min<int>(remaining, cap - slot.count);
            slot.count = (uint16_t)(slot.count + add);
            slot.stackNetworkId = s.nextStackNetworkId++;
            remaining -= add;
        }
    }
    return count - remaining;
}

void resyncInventory(ClientState& s) {
    sendInventoryContent(serverSocket, s.addr, s, InventoryWindowId::Inventory);
    flushGamePackets(serverSocket, s.addr, s);
    broadcastEquipment(s);   // others see what is in the selected slot
}
