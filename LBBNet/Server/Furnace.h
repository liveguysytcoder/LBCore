#pragma once
// ---------------------------------------------------------------------------
// Furnaces, blast furnaces and smokers: contents, burning, cooking, saved progress.
//
//   * The server owns every furnace: slots 0 = ingredient, 1 = fuel, 2 = output, plus cook time, burn time and burn
//     duration, exactly like vanilla (AbstractFurnaceBlockEntity). A furnace is ticked 20 times a second.
//   * A furnace is "adopted" the first time somebody opens it: its contents come from the map's block entity (cook
//     progress included), from the saved state, or are empty. From then on it is saved in the world's block-data file
//     (block_data.nbt, per dimension) and the map's own entity is ignored. Furnaces nobody has opened keep the state
//     the map saved, like a chunk that is not loaded.
//   * The block turns into its lit / unlit variant by itself (furnace <-> lit_furnace, same facing).
//   * Breaking a furnace drops what is inside, once; nothing is lost and nothing is kept.
//   * The screen and item moves are in FurnaceUI.h. Docs: docs/FURNACES.md.
// ---------------------------------------------------------------------------
#include <cstddef>
#include <cstdint>
#include <string>
#include "Smelting.h"
#include "../../LBNet/Server/Clients.h"

namespace furnace {

typedef ClientState::ItemStackSlot Slot;
constexpr int kIngredient = 0, kFuel = 1, kOutput = 2;

struct State {
    smelting::Kind kind = smelting::Kind::Furnace;
    Slot slot[3];
    int cookTime = 0, cookTotal = 200;      // progress and the time one item needs
    int burnTime = 0, burnDuration = 0;     // ticks of fire left, and what the current fuel gave
    float xp = 0;                           // experience earned, not paid out yet (paid as XP orbs when a player takes items from the result slot)
};

// "minecraft:furnace", "minecraft:lit_blast_furnace", ...
bool isFurnaceBlock(const std::string& blockName, smelting::Kind* kind = nullptr, bool* lit = nullptr);
const char* blockNameFor(smelting::Kind kind, bool lit);
const char* entityIdFor(smelting::Kind kind);

// One game tick of the furnace rules; no world access. Returns true when the fire went on or off.
bool tickState(State& f);
// Can this item go into the slot? (the fuel slot takes fuel only, the output slot nothing)
bool mayPlace(int slotIndex, const Slot& item);

// The furnace at this block, adopted if it was not yet; nullptr if the block there is not a furnace.
State* stateAt(int dimension, int32_t x, int32_t y, int32_t z);
// Only if it is already adopted.
State* existing(int dimension, int32_t x, int32_t y, int32_t z);

// Marks a furnace changed by a player; the change is written to disk with the next saveAll().
void touch(int dimension, int32_t x, int32_t y, int32_t z);
void saveAll();                      // writes every changed furnace to block_data.nbt
void installHooks();                 // the block-change hook that drops the contents of a broken furnace
void tick();                         // real time -> game ticks
void tickOnce();
size_t count();
void forgetAll();                    // tests

}  // namespace furnace
