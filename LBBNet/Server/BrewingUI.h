#pragma once
// ---------------------------------------------------------------------------
// The brewing stand screen: opening, keeping it in step with the stand, and which slot a request means.
// The server decides every move (ItemStackRequestPacket.cpp). Refusals are logged with "[Brewing]".
// ---------------------------------------------------------------------------
#include <cstdint>
#include "Brewing.h"
#include "../../LBNet/Platform.h"

namespace brewing {

constexpr uint8_t kWindowId = 11;
constexpr uint8_t kContainerIngredient = 9, kContainerBottles = 10, kContainerFuel = 11;    // ContainerSlotType

bool isBrewingContainer(uint8_t containerId);
// The stand's slot index a request's (container, slot) means, or -1. Only the bottles container looks at the number.
int indexFor(uint8_t containerId, uint8_t slotNum);

bool open(int sock, sockaddr_in addr, ClientState& s, int32_t x, int32_t y, int32_t z);
void onClientClosed(ClientState& s);
void closeFor(ClientState& s);
bool stillUsable(ClientState& s);
State* openState(ClientState& s);                   // the stand this player's screen shows, or nullptr
Slot* slotFor(ClientState& s, uint8_t containerId, uint8_t slotNum);

void afterPlayerChange(ClientState& s);             // tell other viewers, save the stand, then the player
void syncViewers(int dimension, int32_t x, int32_t y, int32_t z, const State& st, unsigned changedSlots, bool progressChanged);
void closeViewersAt(int dimension, int32_t x, int32_t y, int32_t z);
void tickViewers();

void setPlayerSaveHook(void (*hook)(const ClientState&));

}  // namespace brewing
