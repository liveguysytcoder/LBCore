#pragma once
// ---------------------------------------------------------------------------
// Map data: the model, its files (<state folder>/maps/) and the renderer. No networking here (MapNet.h does that).
// Docs: docs/MAPS.md.
// ---------------------------------------------------------------------------
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace maps {

constexpr int kSize = 128, kPixels = kSize * kSize, kMaxScale = 4;

// Everything a map needs to be made. `id` comes from reserveId().
struct MapSpec {
    int64_t id = 0;
    int scale = 0;
    int32_t centerX = 0, centerZ = 0;
    int dimension = 0;
};

struct MapInfo : MapSpec {
    bool locked = false;
    bool rendered = false;                       // the first render is complete
    std::array<uint8_t, kPixels> colors{};       // row-major, colors[z*128+x]; 0 is transparent
};

void load(const std::string& stateDir);          // reads every map; also remembers the folder
void saveAll();                                  // writes the maps whose last write failed

// A new id, recorded on disk BEFORE it is returned, so it is never given out twice. 0: could not be recorded.
int64_t reserveId();
MapInfo* add(const MapSpec& spec);               // stores the map and queues its first render
MapInfo* find(int64_t id);
void lock(int64_t id);
void centreFor(double x, double z, int scale, int32_t& cx, int32_t& cz);   // vanilla's grid

// ---- rendering ----
void queueRender(int64_t id);                    // no effect for a locked map that is already complete, or one already queued
bool rendering(int64_t id);
struct Rendered { int64_t id; bool changed; bool first; };
// Renders at most `maxRows` rows (and stops early after about `budgetMs`, but always does one). Returns the maps finished.
std::vector<Rendered> renderStep(int maxRows = 16, int budgetMs = 15);

// The colour of a map colour byte as R | G<<8 | B<<16 | A<<24 (0 stays fully transparent).
uint32_t rgba(uint8_t colorByte);
uint8_t baseColorFor(const std::string& blockName);   // 0: not drawn (air, glass ...)

}  // namespace maps
