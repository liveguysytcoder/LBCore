#include "ChestView.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "ItemStackIO.h"
#include "../World/BlockEntities.h"
#include "../World/ImportedWorld.h"
#include "../World/WorldEdits.h"
#include <iostream>

using namespace std;

namespace {
constexpr uint8_t kChestWindow = 2;

// The map's chest entity, only if the block is still the untouched map chest.
bool chestAt(int32_t x, int32_t y, int32_t z, Tag& out) {
    string name;
    if (blockEditAt(x, y, z, name)) return false;
    name = trueBlockAt(x, y, z);
    if (name.size() < 5 || name.compare(name.size() - 5, 5, "chest") != 0 || name == "minecraft:ender_chest") return false;
    if (!importedBlockEntity(x, y, z, out)) return false;
    const Tag* id = out.get("id");
    return id && id->s == "Chest";
}
} // namespace

bool openImportedChest(int sock, sockaddr_in clientAddr, ClientState& state, int32_t x, int32_t y, int32_t z) {
    if (!importedWorldActive()) return false;
    Tag first, second;
    if (!chestAt(x, y, z, first)) return false;

    const Tag *px = first.get("pairx"), *pz = first.get("pairz");
    const bool paired = px && pz && chestAt(int32_t(px->i), y, int32_t(pz->i), second);
    vector<const Tag*> halves{&first};
    if (paired) {
        // Same order as vanilla: the half with the smaller x + (z << 15) is on top.
        const bool otherFirst = x + int64_t(z) * 32768 > px->i + pz->i * 32768;
        halves.insert(otherFirst ? halves.begin() : halves.end(), &second);
    }

    vector<ChestItem> slots(halves.size() * 27);
    for (size_t h = 0; h < halves.size(); h++)
        for (ChestItem& item : chestItemsFrom(*halves[h])) slots[h * 27 + size_t(item.slot)] = item;

    vector<uint8_t> open;
    writeVarInt(open, 46);             // ContainerOpen
    writeUByte(open, kChestWindow);
    writeUByte(open, 0);               // ContainerType: container
    writeZigZag32(open, x);
    writeZigZag32(open, y);
    writeZigZag32(open, z);
    writeZigZag64(open, -1);           // no actor
    queueGamePacket(state, open);

    vector<uint8_t> content;
    writeVarInt(content, 49);          // InventoryContent
    writeVarInt(content, kChestWindow);
    writeVarInt(content, uint32_t(slots.size()));
    for (const ChestItem& item : slots) {
        ClientState::ItemStackSlot s;
        if (item.count) {
            s.name = item.name; s.count = item.count; s.aux = item.aux;
            s.blockRuntimeId = item.blockRuntimeId; s.nbt = item.nbt;
            s.stackNetworkId = state.nextStackNetworkId++;
            writeStackDescriptor(content, s);
        } else {
            writeEmptyStackDescriptor(content);
        }
    }
    writeUByte(content, 0);            // FullContainerName: none
    writeBool(content, false);
    writeEmptyStackDescriptor(content); // storage item
    queueGamePacket(state, content);
    flushGamePackets(sock, clientAddr, state);
    cout << "[Bedrock] Opened map chest at (" << x << ", " << y << ", " << z << "), " << slots.size() << " slots\n";
    return true;
}
