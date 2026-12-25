#include "../Server/FurnaceUI.h"
#include "../Server/BrewingUI.h"
#include "ContainerPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../Server/Crafting.h"
#include <iostream>

using namespace std;

static constexpr uint8_t kContainerIdInventory   = 0;    // CONTAINER_ID_INVENTORY
static constexpr uint8_t kContainerTypeInventory = 0xFF; // ContainerType::INVENTORY (-1 as int8)

void sendContainerOpenInventory(int sock, sockaddr_in clientAddr, ClientState& state) {
    vector<uint8_t> packet;
    writeVarInt(packet, 46);                      // packet id: ContainerOpen
    writeUByte(packet, kContainerIdInventory);    // Container Id
    writeUByte(packet, kContainerTypeInventory);  // Container Type
    // BlockPos: X zigzag varint, Y varint, Z zigzag varint. All 0 for the
    // player inventory, where zigzag(0) == varint(0) == 0x00, so the exact
    // encoding of Y does not matter here.
    writeZigZag32(packet, 0);
    writeVarInt(packet, 0);
    writeZigZag32(packet, 0);
    writeZigZag64(packet, -1);                    // Target Actor ID: none

    queueGamePacket(state, packet);
    flushGamePackets(sock, clientAddr, state);
    cout << "[Bedrock] Sent ContainerOpen(inventory)\n";
}

void handleContainerClose(int sock, sockaddr_in clientAddr, ClientState& state,
                          const vector<uint8_t>& data, size_t& offset) {
    uint8_t containerId   = readUByte(data, offset);
    uint8_t containerType = readUByte(data, offset);
    bool serverInitiated  = readBool(data, offset);

    cout << "[Bedrock] ContainerClose: id=" << (int)containerId
         << " type=" << (int)containerType
         << " serverInitiated=" << (serverInitiated ? "true" : "false") << "\n";

    // Whatever is in the crafting grid, an uncollected result or on the cursor goes back to the inventory.
    crafting::returnItems(state, true);
    if (containerId == furnace::kWindowId) furnace::onClientClosed(state);
    if (containerId == brewing::kWindowId) brewing::onClientClosed(state);

    // A close the server started needs no answer. A close the player started
    // is acknowledged by echoing it back.
    if (!serverInitiated) {
        vector<uint8_t> packet;
        writeVarInt(packet, 47);                  // packet id: ContainerClose
        writeUByte(packet, containerId);
        writeUByte(packet, containerType);
        writeBool(packet, false);                 // Server Initiated Close = false (this is the ack)
        queueGamePacket(state, packet);
        flushGamePackets(sock, clientAddr, state);
    }
}
