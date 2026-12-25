#pragma once
#include <string>
#include <cstdint>

using namespace std;

// Vanilla-style block placement rules.
//
// The creative menu hands the client items whose blockRuntimeId is the exact network hash of the
// block (name + states) the item places. We place THAT hash, so every variant (wood types, colours,
// slabs, stairs, ...) comes out right. For blocks whose state depends on how they are placed (log axis,
// slab half, stair/furnace/piston facing, ...) orientedBlockHash() works out the state from the clicked
// face, click position and player yaw/pitch.
//
// Which state keys a block uses is NOT guessed blindly: for each block, a few well-known state layouts are
// tried and one is only adopted if hashing its default value reproduces the item's own runtime id.
// A block that matches none is simply placed with the item's hash (default orientation).

struct PlaceContext {
    int face = 1;                 // clicked face 0=down 1=up 2=north 3=south 4=west 5=east
    float cx = 0.5f, cy = 0.5f, cz = 0.5f;   // click position inside the clicked block (0..1)
    float yaw = 0.0f, pitch = 0.0f;          // player rotation, degrees
};

int32_t orientedBlockHash(const string& name, int32_t itemHash, const PlaceContext& ctx);

// Blocks a placement may overwrite (air, liquids, plants, snow layers ...).
bool blockIsReplaceable(const string& name);
// Blocks that do not stop the player from standing inside them.
bool blockIsPassable(const string& name);

// Vanilla "can this block exist here?" check, applied BEFORE a block is placed. (x, y, z) is the cell the block
// would occupy, `face` the clicked face (0 down .. 5 east). Plants need dirt/grass, torches/ladders/buttons need a
// solid block to attach to, rails/redstone/plates need solid ground, crops need farmland, and so on. Blocks with no
// special rule always return true.
bool blockCanSurviveAt(const string& name, int32_t x, int32_t y, int32_t z, int face);

// Two-block-tall plants (peony, rose bush, lilac, sunflower, tall grass, large fern, pitcher plant): one block per half,
// told apart by the state upper_block_bit. Placing one must create BOTH halves, and breaking/replacing either removes both.
bool isDoublePlant(const string& name);
// 0 = the block at (x,y,z) is no double plant half (or a lone one), 1 = lower half, 2 = upper half. Decided by the
// neighbour of the same kind (a lower half stands on dirt, so a same-kind block below means this one is the upper half).
int doublePlantHalf(int32_t x, int32_t y, int32_t z);
// Network hash of the lower (upper=false) or upper (upper=true) half of the named double plant.
int32_t doublePlantHash(const string& name, bool upper);
