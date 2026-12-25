#pragma once
// ---------------------------------------------------------------------------
// The rules of the anvil, grindstone, loom and enchanting table, as pure functions: stacks in, stack out. No networking,
// no inventory, no random state of their own, so tools/test_workstations.cpp can check every rule directly.
// The screens that call them are in Workstations.cpp.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>
#include "ItemRules.h"

namespace workbench {

typedef itemrules::Slot Slot;
typedef itemrules::Ench Ench;

// ---- anvil (vanilla rules: repair with material, combine two items, apply a book, rename; prior work penalty) ----
struct AnvilResult {
    bool ok = false;
    Slot result;                // the item that comes out (count = the left stack's count)
    int levelCost = 0;          // experience levels the player pays (creative: free)
    int rightUsed = 0;          // how many of the right-hand items are used up (repair material: only as many as needed)
    bool tooExpensive = false;  // would cost 40 or more levels and the player is not in creative
};
constexpr int kMaxNameLength = 50;
std::string cleanName(const std::string& typed);                 // control characters removed, cut to 50 characters
std::string defaultName(const std::string& item);                // "minecraft:diamond_sword" -> "Diamond Sword" (what the screen pre-fills)
AnvilResult anvil(const Slot& left, const Slot& right, const std::string& newName, bool creative);

// ---- grindstone ----
struct GrindResult {
    bool ok = false;
    Slot result;
    int xp = 0;                 // experience points the player gets for the removed enchantments
};
// `roll` picks the random part of the experience (vanilla: half of the removed power rounded up, plus 0 .. that much - 1).
GrindResult grindstone(const Slot& a, const Slot& b, unsigned roll);

// ---- loom ----
struct LoomResult { bool ok = false; Slot result; std::string error; };
constexpr size_t kMaxBannerLayers = 6;
bool isKnownPattern(const std::string& pattern);
const char* patternItemFor(const std::string& pattern);          // the banner pattern item a special design needs; nullptr if none
LoomResult loom(const Slot& banner, const Slot& dye, const Slot& patternItem, const std::string& pattern);

// ---- enchanting table ----
struct EnchantOption {
    int slot = 0;               // 0, 1, 2: the button; costs slot+1 levels and slot+1 lapis lazuli
    int cost = 0;               // the level the player must have (the number on the button)
    std::vector<Ench> enchants;
    std::string name;           // the text in the table's own alphabet
};
// Up to three options for this item with this many bookshelves around the table (0..15). Same seed, same options. Empty for an item
// that cannot be enchanted or already is.
std::vector<EnchantOption> enchantOptions(const Slot& item, int bookshelves, uint32_t seed);
Slot enchanted(const Slot& item, const std::vector<Ench>& list);          // a book becomes an enchanted book
bool isEnchantable(const Slot& item);

}  // namespace workbench
