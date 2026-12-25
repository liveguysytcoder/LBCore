#pragma once
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Sends CraftingData (52 / 0x34): the server's recipes, from the table in Server/RecipeData.cpp, so the client's
// crafting screens and recipe book have something to show. With crafting=false in server.properties, or after the
// client reported this packet as malformed (see handleCraftingDataViolation), the recipe arrays are sent empty
// (the layout that is known to be accepted).
void sendCraftingData(int sock, sockaddr_in clientAddr, ClientState& state);

// The client sent a PacketViolationWarning for CraftingData: our recipe layout is wrong for this client version.
// Recipes are no longer sent (players can still join) until the server is restarted.
void handleCraftingDataViolation();
