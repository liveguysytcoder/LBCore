#include "DimensionArrival.h"
#include "Dimension.h"
#include "ImportedWorld.h"
#include "SpawnPoint.h"
#include "WorldEdits.h"
#include <cmath>
#include <iostream>

void findNetherArrival(float fromX, float fromZ, float& x, float& feetY, float& z) {
    DimensionScope scope(kNether);
    int32_t tx = int32_t(std::floor(fromX / 8.0f)), tz = int32_t(std::floor(fromZ / 8.0f));

    // A map with Nether builds: go to the part of it nearest to the matching spot, not into generated terrain.
    std::vector<std::pair<int32_t, int32_t>> columns;
    importedNearestChunks(tx, tz, 1, columns);
    if (!columns.empty() && (columns[0].first != (tx >> 4) || columns[0].second != (tz >> 4))) {
        tx = columns[0].first * 16 + 8;
        tz = columns[0].second * 16 + 8;
    }

    SpawnWorldView view;
    view.blockAt = [](int32_t bx, int32_t by, int32_t bz) { return trueBlockAt(bx, by, bz); };
    view.minY = dimensionMinY();
    view.maxY = 122;                       // never on top of the bedrock roof
    SpawnSpot spot;
    if (findSafeSpawn(view, tx, 40, tz, true, spot) == SpawnResult::NoSafeSpot) {
        spot = {tx, 64, tz};
        std::cout << "[Dimension] no safe place found in the Nether; building a platform at " << tx << ", 63, " << tz << "\n";
        for (int dx = -1; dx <= 1; dx++)
            for (int dz = -1; dz <= 1; dz++) {
                recordBlockEdit(tx + dx, 63, tz + dz, "minecraft:netherrack");
                recordBlockEdit(tx + dx, 64, tz + dz, "minecraft:air");
                recordBlockEdit(tx + dx, 65, tz + dz, "minecraft:air");
            }
    }
    x = float(spot.x) + 0.5f;
    feetY = float(spot.y);
    z = float(spot.z) + 0.5f;
}

void prepareEndArrival(float& x, float& feetY, float& z) {
    DimensionScope scope(kEnd);
    const int cx = 100, cy = 48, cz = 0;               // centre of the platform, same place the generated terrain puts it
    int rebuilt = 0;
    for (int dx = -2; dx <= 2; dx++)
        for (int dz = -2; dz <= 2; dz++)
            for (int dy = 0; dy <= 3; dy++) {
                const char* want = dy == 0 ? "minecraft:obsidian" : "minecraft:air";
                if (trueBlockAt(cx + dx, cy + dy, cz + dz) == want) continue;
                recordBlockEdit(cx + dx, cy + dy, cz + dz, want);
                rebuilt++;
            }
    if (rebuilt) std::cout << "[Dimension] rebuilt " << rebuilt << " blocks of the End arrival platform\n";
    x = float(cx) + 0.5f;
    feetY = float(cy + 1);
    z = float(cz) + 0.5f;
}
