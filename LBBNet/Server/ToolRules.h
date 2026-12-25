#pragma once
// ---------------------------------------------------------------------------
// Tools and melee weapons: the data behind mining, drops, durability and attack damage (Bedrock values).
// Pure functions over names and item NBT: no networking, no world access (tools/test_tools.cpp tests them).
//
// A block that no rule matches is treated as "hardness 1.5, any tool, drops itself" and logged once, so an
// unknown or newer block can never crash anything or become unmineable.
// ---------------------------------------------------------------------------
#include <string>
#include "../../LBNet/Server/Clients.h"

namespace toolrules {

enum class Kind { None, Sword, Pickaxe, Axe, Shovel, Hoe, Shears, Trident, Mace, Spear };
// tier: 0 not tiered, 1 wood / gold, 2 stone / copper, 3 iron, 4 diamond / netherite
struct Tool { Kind kind = Kind::None; int tier = 0; float speed = 1.0f; };
Tool toolInfo(const std::string& itemName);

struct Block {
    float hardness = 1.5f;          // < 0: unbreakable, 0: instant
    Kind tool = Kind::None;         // the kind that mines it faster
    int minTier = 0;                // > 0: drops only with `tool` of at least this tier
    bool known = true;              // false: no rule matched
};
Block blockInfo(const std::string& blockName);

// Does breaking `blockName` with this item give its drops?
bool canHarvest(const std::string& blockName, const std::string& itemName);
// Vanilla break time in ticks (1: instant). Underwater / in-air penalties and potion effects are not included.
int breakTicks(const std::string& blockName, const std::string& itemName, int efficiency);

// ---- enchantments of a stack (0: not there) ----
constexpr int kKnockback = 12, kEfficiency = 15, kUnbreaking = 17, kFortune = 18;
constexpr int kPower = 19, kPunch = 20, kFlame = 21, kInfinity = 22, kImpaling = 29, kRiptide = 30, kLoyalty = 31,
              kChanneling = 32, kMultishot = 33, kPiercing = 34, kQuickCharge = 35;
int enchantLevel(const ClientState::ItemStackSlot& s, int enchantId);

// Melee damage in the hand, the player's own 1 included (1 for a fist or anything that is not a weapon).
float attackDamage(const std::string& itemName);

// Durability an item loses for breaking a block of this hardness / for hitting something (0: none).
int breakWear(const std::string& itemName, float hardness);
int attackWear(const std::string& itemName);
// Applies `amount` points of wear to the stack, with Unbreaking and the Unbreakable tag. `roll` returns a
// number in [0, n). True if the item broke (the slot is then empty).
bool applyWear(ClientState::ItemStackSlot& s, int amount, int (*roll)(int n));

}  // namespace toolrules
