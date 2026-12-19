#include "ItemRegistryPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include <cstdlib>
#include <iostream>

using namespace std;

extern const unsigned char kItemRegistryBody[];
extern const size_t kItemRegistryBodyLen;
extern const unsigned char kItemRegistryBodyLegacy[];
extern const size_t kItemRegistryBodyLegacyLen;

void sendItemRegistry(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    // Gamepacket header (varint) for ItemRegistry = 162 (0xA2), followed by
    // the pre-encoded array of all vanilla items (2080 in 26.60) -- see
    // ItemRegistryData.cpp for the real per-item field layout (name,
    // runtime id, component-based flag, version, nbt), confirmed directly
    // against the protocol.json schema rather than gophertunnel's Go
    // struct, which was missing the version+nbt fields for this protocol
    // revision. An empty item list here is what was causing the client to
    // crash right after PlayStatus(PlayerSpawn): it needs this full table
    // to resolve item stacks once it actually spawns in.
    vector<uint8_t> packet;
    writeVarInt(packet, 162);

    // Default: the vanilla version flags (most items are version 2 = None). LB_ITEM_REGISTRY=legacy sends every
    // item as legacy / not component based, which is what this server did before.
    const char* mode = getenv("LB_ITEM_REGISTRY");
    const bool legacy = mode && string(mode) == "legacy";
    const unsigned char* body = legacy ? kItemRegistryBodyLegacy : kItemRegistryBody;
    const size_t len = legacy ? kItemRegistryBodyLegacyLen : kItemRegistryBodyLen;
    packet.insert(packet.end(), body, body + len);

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent ItemRegistry (" << len << " bytes, 2080 items, " << (legacy ? "all legacy" : "vanilla version flags") << ")\n";
}

void sendEmptyItemRegistry(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    vector<uint8_t> packet;
    writeVarInt(packet, 162); // ItemRegistry
    writeVarInt(packet, 0);   // Item Data: array count = 0 (no custom items)
    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent ItemRegistry (2nd time, empty -- custom items only)\n";
}
