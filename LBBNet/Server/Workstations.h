#pragma once
// ---------------------------------------------------------------------------
// Anvil, enchanting table, grindstone, loom and cartography table: what happens when the client says "I crafted" at one of them.
//
//   * The rules themselves are pure functions (Workbench.h, ItemRules.h). This file applies them to what is REALLY in the
//     player's screen slots: the server looks at the slots, works out the result itself, takes the items and the experience
//     levels itself, and puts the result into the output slot. What the client says it predicted is never trusted; the
//     "Consume" actions that follow a craft are ignored for the slots the server already emptied.
//   * Enchanting table: the server offers three options (PlayerEnchantOptions) when an item is put in, and applies exactly
//     the option the client picks. Docs: docs/WORKSTATIONS.md.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>
#include "Crafting.h"
#include "MapData.h"
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

namespace workstation {

struct Outcome {
    bool ok = false;
    bool producedOutput = false;                       // a result is waiting in the output slot (container 60, slot 50)
    std::vector<int> consumedSlots;                    // UI slot numbers the server emptied itself
    std::vector<std::pair<int, int>> touched;          // (container, slot) whose new contents the response reports
    bool inventoryChanged = false;
    // Cartography: map changes, carried out only when the whole request stands.
    std::vector<maps::MapSpec> newMaps;
    std::vector<int64_t> lockMaps;
};

// Each checks that its screen is open, that the slots hold a valid job and that the player can pay; otherwise nothing changes.
Outcome anvilCraft(ClientState& s, const std::string& typedName);
Outcome grindstoneCraft(ClientState& s);
Outcome loomCraft(ClientState& s, const std::string& pattern, int times);
Outcome cartographyCraft(ClientState& s);
Outcome enchantPick(ClientState& s, uint32_t optionNetId);

// After a request at the enchanting table: offer new options when the item changed.
void afterRequest(int sock, sockaddr_in addr, ClientState& s);

// Bookshelves that count for an enchanting table at x,y,z (the ring two blocks away, one or two high, nothing in between), 0..15.
int countBookshelves(int dimension, int32_t x, int32_t y, int32_t z);

}  // namespace workstation
