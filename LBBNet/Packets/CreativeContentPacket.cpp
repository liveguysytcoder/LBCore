#include <cstdlib>
#include "CreativeContentPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "CreativeItemData.h"
#include "ItemStackIO.h"
#include <iostream>

using namespace std;

void sendCreativeContent(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    vector<uint8_t> packet;
    writeVarInt(packet, 145);   // CreativeContent
    writeVarInt(packet, 0);     // Groups: array count = 0
    writeVarInt(packet, 0);     // Entries: array count = 0
    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent CreativeContent (empty -- matches gophertunnel's handshake default)\n";
}

// The REAL, populated Creative item list. Confirmed against Dragonfly's
// own session.New() (server/session/session.go): this is sent AFTER
// SetLocalPlayerAsInitialised, during session setup -- NOT during the
// initial StartGame handshake. See sendCreativeContent() below for the
// one that belongs in the handshake itself.
//
// UPDATED: now sends every item this server has actually registered
// (ItemRegistry's full 1934-entry table, via ItemLookup.h's
// kRegisteredItems -- see ItemLookupData.cpp for where that came from)
// instead of a hand-picked ~40-item subset -- "as many items and blocks as
// are registered" is exactly what the creative menu should offer, since
// that's the same table the client already resolves every item stack
// against.
//
// ALSO FIXED: CreativeItemNetworkID here used to be written 0-based (the
// plain loop index i). Confirmed against Dragonfly's real
// server/session/player.go creativeContent(): it writes
// `CreativeItemNetworkID: uint32(index) + 1` -- 1-based -- and its own
// handler for taking an item back out (handleCreativeCraft(), in
// server/session/handler_crafting.go) does `index := a.CreativeItemNetworkID - 1`
// to undo that same +1. Sending 0-based here meant a real client's first
// reference to "the item at network id 1" (meaning our index 0) was
// actually being matched against nothing (id 0 is universally the
// "empty stack" sentinel elsewhere in this protocol), and every id after
// that was one entry off from what the client meant. See
// ItemStackRequestPacket.cpp's handling of CraftCreativeStackRequestAction
// for the matching -1 on the read side.
void sendCreativeContentWithItems(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    // The real vanilla creative menu (see CreativeItemData.h). Layout (CreativeContentPacketPayload):
    //   Groups  : array { Category u8, Name string, Icon ItemInstance }
    //   Entries : array { Creative Net Id varuint, Item ItemInstance, Group Index varuint }
    vector<uint8_t> packet;
    writeVarInt(packet, 145);

    const auto& groups = creativeMenuGroups();
    writeVarInt(packet, (uint32_t)groups.size());
    for (uint32_t src : groups) {
        const CreativeGroupDef& g = kCreativeGroups[src];
        writeUByte(packet, g.category);
        writeString(packet, g.name);
        writeItemInstance(packet, g.icon.networkId, g.icon.networkId ? 1 : 0, g.icon.aux,
                          creativeWireBlockId(g.icon), kCreativeNbtBlob + g.icon.nbtOffset, g.icon.nbtLen);
    }

    const auto& entries = creativeMenuEntries();
    writeVarInt(packet, (uint32_t)entries.size());
    for (size_t i = 0; i < entries.size(); i++) {
        const CreativeItemDef& it = *entries[i].item;
        writeVarInt(packet, (uint32_t)(i + 1));                       // Creative Net Id (1-based)
        writeItemInstance(packet, it.networkId, 1, it.aux, creativeWireBlockId(it),
                          kCreativeNbtBlob + it.nbtOffset, it.nbtLen); // Item Instance, count = 1
        writeVarInt(packet, entries[i].sentGroup); // Group Index
    }

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent CreativeContent (" << entries.size() << " items in " << groups.size()
         << " groups" << (creativeNbtEnabled() ? "" : "; NBT items left out, set LB_CREATIVE_NBT=1 to include them")
         << ")\n";
}
