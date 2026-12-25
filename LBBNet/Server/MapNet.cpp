#include "MapNet.h"
#include "ItemRules.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GameMode.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/PlayerInventory.h"
#include "../../LBNet/Server/Server.h"
#include <iostream>
#include <map>
#include <set>

using namespace std;

namespace maps {
namespace {

map<int64_t, set<ClientState*>> g_waiting;       // map id -> players to send it to when it is rendered

void sendNow(ClientState& s, const MapInfo& m) {
    vector<uint8_t> p;
    writeMapItemData(p, m);
    queueGamePacket(s, p);
    flushGamePackets(serverSocket, s.addr, s);
    cout << "[Maps] sent map " << m.id << " (" << p.size() << " bytes) to " << s.displayName << "\n";
}

}  // namespace

int64_t idOf(const ClientState::ItemStackSlot& item) {
    if (item.count == 0 || item.name != "minecraft:filled_map") return 0;
    return itemrules::nbtLong(item.nbt, "map_uuid", 0);
}

void setId(ClientState::ItemStackSlot& item, int64_t id) {
    itemrules::setNbtLong(item.nbt, "map_uuid", id);
    itemrules::setNbtInt(item.nbt, "map_name_index", int(id));
}

void writeMapItemData(vector<uint8_t>& p, const MapInfo& m) {
    const uint32_t flags = kFlagInit | kFlagTexture;
    writeVarInt(p, 67);                          // ClientBoundMapItemData
    writeZigZag64(p, m.id);
    writeVarInt(p, flags);
    writeUByte(p, uint8_t(m.dimension));
    writeBool(p, m.locked);
    writeZigZag32(p, m.centerX);                 // origin
    writeVarInt(p, 0);
    writeZigZag32(p, m.centerZ);
    writeVarInt(p, 1);                           // Initialisation: the map ids
    writeZigZag64(p, m.id);
    writeUByte(p, uint8_t(m.scale));
    writeZigZag32(p, kSize);                     // Texture: width, height, x offset, y offset
    writeZigZag32(p, kSize);
    writeZigZag32(p, 0);
    writeZigZag32(p, 0);
    writeVarInt(p, kPixels);
    for (uint8_t c : m.colors) writeVarInt(p, rgba(c));
}

void sendMap(ClientState& s, int64_t id) {
    const MapInfo* m = find(id);
    if (!m) { cout << "[Maps] no data for map " << id << " (asked for " << s.displayName << ")\n"; return; }
    if (!m->rendered) { g_waiting[id].insert(&s); queueRender(id); return; }
    sendNow(s, *m);
}

void handleMapInfoRequest(int, sockaddr_in, ClientState& s, const vector<uint8_t>& data, size_t offset) {
    try {
        const int64_t id = readZigZag64(data, offset);
        cout << "[Maps] MapInfoRequest for map " << id << " from " << s.displayName << "\n";
        sendMap(s, id);
    } catch (const exception& e) {
        cout << "[Maps] could not read a MapInfoRequest (" << e.what() << ")\n";
    }
}

bool useEmptyMap(ClientState& s) {
    const uint8_t sel = s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0;
    ClientState::ItemStackSlot& held = s.mainInventory[sel];
    if (held.count == 0 || held.name != "minecraft:empty_map") return false;
    if (s.vit.dead || s.gameMode == gm::Spectator) return true;
    const bool creative = gm::isCreative(s.gameMode);
    ResolvedItem item;
    if (!resolveItemName("minecraft:filled_map", 0, item)) { cout << "[Maps] filled_map is not a known item\n"; return true; }
    const bool intoHand = !creative && held.count == 1;
    int free = -1;
    for (size_t i = 0; i < s.mainInventory.size() && free < 0; i++) if (s.mainInventory[i].count == 0) free = int(i);
    if (!intoHand && free < 0) { cout << "[Maps] no room for a filled map (" << s.displayName << ")\n"; resyncInventory(s); return true; }

    MapSpec spec;
    spec.id = reserveId();
    if (!spec.id) { resyncInventory(s); return true; }
    spec.dimension = s.dimension;
    centreFor(s.posX, s.posZ, 0, spec.centerX, spec.centerZ);
    add(spec);

    ClientState::ItemStackSlot filled;
    filled.name = item.name;
    filled.count = 1;
    setId(filled, spec.id);
    filled.stackNetworkId = s.nextStackNetworkId++;
    if (intoHand) held = filled;
    else {
        if (!creative) { held.count--; held.stackNetworkId = s.nextStackNetworkId++; }
        s.mainInventory[size_t(free)] = filled;
    }
    resyncInventory(s);
    cout << "[Maps] " << s.displayName << " made map " << spec.id << " at " << spec.centerX << ", " << spec.centerZ << "\n";
    sendMap(s, spec.id);
    return true;
}

void tick() {
    for (const Rendered& r : renderStep()) {
        const MapInfo* m = find(r.id);
        if (!m) continue;
        const set<ClientState*> waiting = std::move(g_waiting[r.id]);
        g_waiting.erase(r.id);
        forEachClient([&](ClientState& c) {
            const uint8_t sel = c.selectedHotbarSlot < 9 ? c.selectedHotbarSlot : 0;
            if (waiting.count(&c) || (r.changed && !r.first && idOf(c.mainInventory[sel]) == r.id)) sendNow(c, *m);
        });
    }
    // Every 100 ticks: redraw the unlocked maps that players are holding.
    static int ticks = 0;
    if (++ticks < 100) return;
    ticks = 0;
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        const uint8_t sel = c.selectedHotbarSlot < 9 ? c.selectedHotbarSlot : 0;
        const MapInfo* m = find(idOf(c.mainInventory[sel]));
        if (m && !m->locked && m->dimension == c.dimension) queueRender(m->id);
    });
}

}  // namespace maps
