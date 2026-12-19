#pragma once
// ---------------------------------------------------------------------------
// Vanilla water and lava (Overworld rules): flow, falling, drying up, infinite water, obsidian / cobblestone /
// stone, washing away plants and torches, waterlogging.
//
// How it works (see docs/LIQUIDS.md):
//  * Nothing scans the world. A liquid only moves after a block NEAR IT changes: recordBlockEdit() calls
//    noteBlockEdit(), which marks that cell and its six neighbours. Liquids that come with an imported map are
//    never touched until then, so a map's oceans, lava lakes and flowing blocks stay exactly as they were saved.
//  * Flow follows Java/Bedrock's FlowingFluid: water ticks every 5 game ticks, lava every 30; a cell pulls its level
//    from its neighbours, spreads down first, otherwise sideways towards the nearest drop (4 blocks for water, 2 for
//    lava); water spreads 7 blocks and lava 3.
//  * Only loaded areas update: a cell counts as loaded when a spawned player holds its chunk. Work for a chunk
//    nobody holds is parked and resumes when a player gets the chunk again.
//  * At most `liquid-updates-per-tick` flow updates run per game tick (the rest simply waits), and all block changes
//    of a tick go out as one batch per player.
//  * Water inside a block (slab, stairs, fence, ...) is the block's SECOND layer, kept in liquid_layer1.bin next to
//    block_edits.bin. Pending updates are saved to liquid_ticks.nbt so a flow interrupted by a restart carries on.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>

namespace liquid {

enum class Kind : uint8_t { None = 0, Water = 1, Lava = 2 };

struct Fluid {
    Kind kind = Kind::None;
    uint8_t amount = 0;      // 0 none, 1..7 flowing (7 = nearly full), 8 = source or falling column
    bool falling = false;
    bool source() const { return kind != Kind::None && amount == 8 && !falling; }
    bool operator==(const Fluid& o) const { return kind == o.kind && amount == o.amount && falling == o.falling; }
};

// What a cell holds, as far as liquids care.
struct Cell {
    Fluid fluid;
    bool inLayer1 = false;   // waterlogged: the water is the second layer of the block named `name`
    bool hold = false;       // a liquid may flow into this cell (air, a washable block, another liquid)
    bool washable = false;   // plants, torches, ... a flow destroys them
    std::string name;
};
Cell cellAt(int32_t x, int32_t y, int32_t z);

// ---- startup / shutdown / main loop
void load(const std::string& stateDir);   // liquid_layer1.bin + liquid_ticks.nbt; call after loadBlockEdits()
void save();                              // writes the pending updates (waterlogging is logged as it changes)
void tick();                              // call every main-loop pass; paces itself to 20 Hz
bool busy();                              // work is queued: the main loop should poll quickly
size_t pendingUpdates();                  // queued cells (flow + neighbour checks + parked), for logs and tests
void clearPending();                      // drops all queued work (tests, load)
size_t maxFlowUpdatesPerTick();           // highest number of flow updates any single tick ran since the last reset (tests)
void resetStats();

// ---- hooks called by recordBlockEdit() (World/WorldEdits.cpp)
void beforeBlockEdit(int32_t x, int32_t y, int32_t z, const std::string& newBlockName);
void noteBlockEdit(int32_t x, int32_t y, int32_t z);

// ---- waterlogging layer, used while building chunks (Packets/LevelChunkPacket.cpp, SubChunkPacket.cpp)
bool chunkHasLayer1(int32_t chunkX, int32_t chunkZ);
// True and `hash` set where this server decided the second layer (air hash = cleared); otherwise the map's own
// second layer applies.
bool layer1Override(int32_t x, int32_t y, int32_t z, int32_t& hash);

// ---- buckets (Packets/Bucket.cpp)
bool isWaterloggable(const std::string& blockName);
Kind kindOfBlockName(const std::string& blockName);       // "minecraft:water"/"flowing_water" -> Water, lava likewise
bool canPickUp(int32_t x, int32_t y, int32_t z, Kind& kind);   // a source block, or the water inside a block
bool pickUp(int32_t x, int32_t y, int32_t z, Kind& kind);
bool canPlace(Kind kind, int32_t x, int32_t y, int32_t z);
bool place(Kind kind, int32_t x, int32_t y, int32_t z);        // source block, or waterlogs the block there

}  // namespace liquid
