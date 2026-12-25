#pragma once
// ---------------------------------------------------------------------------
// Smelting data: what a furnace, blast furnace and smoker can cook, how long, and what burns for how long.
// Values are the vanilla ones (Java / Bedrock agree for everything listed). Edit Smelting.cpp to change them;
// tools/test_furnace.cpp checks that every name exists in the server's item registry.
// Not covered: campfire / soul campfire cooking, items added by the newest game versions that have no recipe
// here (they simply do not cook).
// ---------------------------------------------------------------------------
#include <cstddef>
#include <string>
#include <vector>

namespace smelting {

enum class Kind { Furnace = 0, Blast = 1, Smoker = 2 };

struct Recipe {
    std::string in, out;     // item names; the input's aux value / NBT is ignored
    float xp = 0;            // experience for one result (kept in the furnace, paid out as XP orbs when the result is taken)
    unsigned char kinds = 0; // bit 0 furnace, bit 1 blast furnace, bit 2 smoker
};

// The recipe a furnace of this kind uses for this input, or nullptr.
const Recipe* find(const std::string& itemName, Kind kind);
// Every recipe (tests).
const std::vector<Recipe>& all();

// Ticks to cook one item: 200 in a furnace, 100 in a blast furnace and a smoker.
int cookTicks(Kind kind);

// Ticks one item burns; 0 = not a fuel.
int fuelTicks(const std::string& itemName);
// What a fuel leaves behind (a lava bucket leaves an empty bucket); nullptr if nothing.
const char* fuelRemainder(const std::string& itemName);

}  // namespace smelting
