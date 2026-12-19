#pragma once
// Which dimension the code is working in. The server loop is single threaded, so world functions
// (trueBlockAt, recordBlockEdit, liquids, ...) act on currentDimension(); whoever handles a player,
// a falling block or an item opens a DimensionScope for it first. Default: Overworld.
// The numbers are the ones the Bedrock protocol and the map files use.
#include <cstdint>

constexpr int kOverworld = 0, kNether = 1, kEnd = 2, kDimensionCount = 3;

inline int g_currentDimension = kOverworld;
inline int currentDimension() { return g_currentDimension; }
inline int validDimension(int d) { return d >= 0 && d < kDimensionCount ? d : kOverworld; }

struct DimensionScope {
    int previous;
    explicit DimensionScope(int d) : previous(g_currentDimension) { g_currentDimension = validDimension(d); }
    ~DimensionScope() { g_currentDimension = previous; }
    DimensionScope(const DimensionScope&) = delete;
    DimensionScope& operator=(const DimensionScope&) = delete;
};

// Lowest and highest block of a dimension: Overworld -64..319, Nether 0..127, End 0..255.
inline int32_t dimensionMinYOf(int d) { return d == kOverworld ? -64 : 0; }
inline int32_t dimensionMaxYOf(int d) { return d == kNether ? 127 : d == kEnd ? 255 : 319; }
inline int32_t dimensionMinY() { return dimensionMinYOf(g_currentDimension); }
inline int32_t dimensionMaxY() { return dimensionMaxYOf(g_currentDimension); }
inline const char* dimensionName(int d) { return d == kNether ? "Nether" : d == kEnd ? "End" : "Overworld"; }

// A player whose feet are this far below the lowest block has fallen out of the world.
inline bool fellIntoVoid(float feetY) { return feetY < float(dimensionMinY() - 64); }
