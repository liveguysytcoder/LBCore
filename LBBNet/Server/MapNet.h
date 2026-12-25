#pragma once
// ---------------------------------------------------------------------------
// Maps on the wire and in the hand: ClientBoundMapItemData (67), MapInfoRequest (68), using an empty map, the map
// item's NBT and the per-tick rendering. The byte layouts are not verified against a real client (docs/MAPS.md).
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>
#include "MapData.h"
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

namespace maps {

constexpr uint32_t kFlagTexture = 0x02, kFlagDecoration = 0x04, kFlagInit = 0x08;

int64_t idOf(const ClientState::ItemStackSlot& item);                  // 0: not a filled map with an id
void setId(ClientState::ItemStackSlot& item, int64_t id);              // map_uuid + map_name_index

void writeMapItemData(std::vector<uint8_t>& packet, const MapInfo& map);   // the whole game packet, id included
// Sends the map now; while its first render is running, when that finishes.
void sendMap(ClientState& s, int64_t id);
void handleMapInfoRequest(int sock, sockaddr_in addr, ClientState& s, const std::vector<uint8_t>& data, size_t offset);

// Right-click in the air with an empty map in the hand. True: the click was dealt with.
bool useEmptyMap(ClientState& s);

void tick();                                     // one game tick: rendering and the held map's refresh

}  // namespace maps
