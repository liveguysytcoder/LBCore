#pragma once
// ---------------------------------------------------------------------------
// Brewing stands: contents, fuel, brewing, saved progress. Works like Furnace.h.
//
//   * Slots: 0 ingredient, 1..3 bottles, 4 blaze powder. A brew takes 400 ticks and one fuel charge; one blaze powder
//     gives 20 charges.
//   * A stand is adopted the first time somebody opens it (map "BrewingStand" entity, saved state, or empty) and is
//     then kept in block_data.nbt. Breaking it drops the contents once.
//   * The block shows which bottle slots are filled (brewing_stand_slot_a/b/c_bit).
//   * The screen and item moves are in BrewingUI.h, the recipes in Potions.h. Docs: docs/BREWING.md.
// ---------------------------------------------------------------------------
#include <cstddef>
#include <cstdint>
#include <string>
#include "../../LBNet/Server/Clients.h"

namespace brewing {

typedef ClientState::ItemStackSlot Slot;
constexpr int kIngredient = 0, kFirstBottle = 1, kLastBottle = 3, kFuel = 4, kSlots = 5;
constexpr int kBrewTicks = 400, kFuelCharges = 20;

struct State {
    Slot slot[kSlots];
    int brewTime = 0;           // ticks left of the current brew, 0 = idle
    int fuel = 0, fuelTotal = 0;
    std::string brewing;        // the ingredient the current brew started with
    int spilledBottles = 0;     // empty bottles (dragon breath) with no free slot; the world tick drops them
};

bool isStandBlock(const std::string& blockName);
int32_t blockHash(bool a, bool b, bool c);          // the stand with these bottle slots filled

void tickState(State& s);                           // one game tick of the rules; no world access
bool mayPlace(int slotIndex, const Slot& item);     // only the item kind; see maxCount for the number
int maxCount(int slotIndex);                        // 1 for a bottle slot, else 64

State* stateAt(int dimension, int32_t x, int32_t y, int32_t z);     // adopts; nullptr if the block is no stand
State* existing(int dimension, int32_t x, int32_t y, int32_t z);    // only if already adopted
void touch(int dimension, int32_t x, int32_t y, int32_t z);
void saveAll();
void installHooks();
void tick();                // ONE game tick (20 a second)
size_t count();
void forgetAll();           // tests

}  // namespace brewing
