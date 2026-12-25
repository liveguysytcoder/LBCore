#pragma once
// What held tools do in the world: they wear out, a hoe tills, an axe strips logs, a shovel makes paths.
#include "../Packets/ItemUse.h"
#include "../../LBNet/Server/Clients.h"

namespace tooluse {

// Takes `amount` durability off the item in the selected hotbar slot (not in creative), tells the player, and
// plays the break sound when it is used up.
void wearHeld(ClientState& s, int amount);

// A right-click on a block with a hoe, axe or shovel. False: this tool does nothing to that block (the caller
// carries on). True: handled, including a refusal (lobby protection, game mode, reach).
bool useOnBlock(ClientState& s, const ItemUseTx& tx);

}  // namespace tooluse
