#pragma once
// ---------------------------------------------------------------------------
// What a brewing stand can brew: the vanilla potion graph as data. No world, no network.
// Potion kinds are the item's data value (aux): 0 water, 1 mundane, 4 awkward ... see docs/BREWING.md.
// The same table drives the server's brewing and the potion mixes sent in CraftingData.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>

namespace potions {

struct Mix { uint32_t from; const char* reagent; uint32_t to; };        // effect change; the bottle type stays
struct Container { const char* from; const char* reagent; const char* to; };   // bottle type change; the potion stays

const std::vector<Mix>& mixes();
const std::vector<Container>& containers();

bool isBottle(const std::string& name);          // potion, splash potion or lingering potion (NOT the empty glass bottle)
bool isIngredient(const std::string& name);      // can go into the top slot
// What `ingredient` turns a bottle into. False: this pair does nothing.
bool brew(const std::string& ingredient, const std::string& bottle, uint32_t aux, std::string& outName, uint32_t& outAux);

}  // namespace potions
