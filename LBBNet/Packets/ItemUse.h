#pragma once
#include <vector>
#include <cstdint>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// A decoded "use item" transaction (right-click with an item). It reaches the server two ways:
//   * embedded in PlayerAuthInput when input flag 34 (PerformItemInteraction) is set  <- what a real client does
//   * as a standalone InventoryTransaction (id 30) of type UseItem
struct ItemUseTx {
    int32_t actionType = 0;      // 0 Place (click block), 1 Use (click air), 2 Destroy, 3 UseAsAttack
    uint8_t trigger = 0;
    int32_t bx = 0, by = 0, bz = 0;
    int32_t face = 0;
    int32_t hotbarSlot = 0;
    uint8_t hand = 0;
    int16_t heldId = 0;          // item id the client believes is in hand
    float fromX = 0, fromY = 0, fromZ = 0;
    float clickX = 0, clickY = 0, clickZ = 0;
    uint32_t targetBlockId = 0;
};

// Reads the part from the Actions list onward. `txTypePrefix` = a TransactionType varuint precedes the actions
// (standalone packet). Handles both optional encodings seen in the docs / on the wire by trying one and
// validating the result, then the other. Returns false if neither decodes sanely.
bool readItemUseTransaction(const vector<uint8_t>& d, size_t& off, bool standalone, ItemUseTx& out);

void handleItemUse(int sock, sockaddr_in clientAddr, ClientState& state, const ItemUseTx& tx);

// Called when a client reports a PacketViolationWarning for packet 123 (LevelSoundEvent): stops sending place sounds.
void handlePlaceSoundViolation();
