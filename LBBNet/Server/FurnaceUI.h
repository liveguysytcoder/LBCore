#pragma once
// ---------------------------------------------------------------------------
// The furnace screen: opening it, keeping it in step with the furnace, and the item moves the client asks for.
//
//   * Opening (right-click) is checked: block is a furnace, reach, game mode; lobby visitors never get here (Protection).
//   * Item moves arrive as ItemStackRequests (ItemStackRequestPacket.cpp). They resolve to the furnace's own slots through
//     slotFor(); the server decides every move itself: output slot is take-only, fuel slot takes fuel only, counts are
//     clamped to what is really there, stack limits apply. A request for a screen that is not open changes nothing.
//   * Every change is written to disk at once (furnace and player), so a crash cannot leave an item in both places.
//   * The screen closes (items on the cursor go back to the inventory) when the block is gone or the player walks away.
// ---------------------------------------------------------------------------
#include <cstdint>
#include "Furnace.h"
#include "../../LBNet/Platform.h"

namespace furnace {

constexpr uint8_t kWindowId = 4;
// Container names the client uses in item requests (ContainerSlotType).
constexpr uint8_t kContainerFuel = 24, kContainerIngredient = 25, kContainerResult = 26;

bool isFurnaceContainer(uint8_t containerId);

bool open(int sock, sockaddr_in addr, ClientState& s, int32_t x, int32_t y, int32_t z);
void onClientClosed(ClientState& s);               // the client closed the screen (ContainerClose)
void closeFor(ClientState& s);                     // the server closes it (block gone, too far, ...)
bool stillUsable(ClientState& s);                  // closes the screen and returns false if it is not usable any more

// The furnace slot a request means, or nullptr (screen not open / not a furnace container). The slot number the
// client sends is ignored: the container name says which slot it is.
Slot* slotFor(ClientState& s, uint8_t containerId, int* slotIndex = nullptr);
bool placeAllowed(uint8_t containerId, const Slot& item);

// A request moved items in or out of the furnace: tell the other players looking at it, save, restart the cooking check.
void afterPlayerChange(ClientState& s);
void beforeRequest(ClientState& s);               // remembers the result-slot count, so taking items can pay the stored XP
// The furnace changed by itself (a tick): update everybody looking at it.
void syncViewers(int dimension, int32_t x, int32_t y, int32_t z, const State& f, unsigned changedSlots, bool progressChanged);
void closeViewersAt(int dimension, int32_t x, int32_t y, int32_t z);   // the block was broken
void tickViewers();                                 // closes screens that are no longer usable

// Saves the player right after a furnace move (set once at startup; null in tests).
void setPlayerSaveHook(void (*hook)(const ClientState&));

}  // namespace furnace
