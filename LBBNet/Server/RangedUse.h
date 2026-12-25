#pragma once
// What the player does with a bow, crossbow, trident or thrown item. The server decides whether a shot happens, how
// fast it is and what it costs. docs/PROJECTILES.md.
#include "../../LBNet/Server/Clients.h"

namespace rangedUse {

// Click in the air with something in hand (ItemUse, actionType 1). True = handled (the caller must stop).
bool onUse(ClientState& s);
// The player let go (ReleaseItem action 0). True = handled.
bool onRelease(ClientState& s);
// Player changed hotbar slot / died / left: forget a draw in progress.
void cancelDraw(ClientState& s);

}  // namespace rangedUse
