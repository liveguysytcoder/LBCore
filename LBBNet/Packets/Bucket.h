#pragma once
// Empty, water and lava buckets: scoop a source (or the water inside a block), pour a source or waterlog a block.
// Survival: the bucket in hand turns into the other one (a stack of empty buckets gives one filled bucket to the
// inventory, or drops it when full). Creative: nothing is used up. Lobby protection and reach apply like for blocks.
#include <string>
#include "ItemUse.h"

bool isBucketItem(const std::string& itemName);
// Handles a right-click on a block (ItemUseTx.actionType 0) with a bucket in the selected hotbar slot.
// Always answers the client (block + slot) so that a refused or impossible action is undone on its screen.
void handleBucketUse(int sock, sockaddr_in clientAddr, ClientState& state, const ItemUseTx& tx);
