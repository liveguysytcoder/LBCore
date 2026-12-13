#include "WorldEdits.h"
#include "Gravity.h"
#include "../Server/FileUtil.h"
#include "../Packets/LevelChunkPacket.h" // kTerrainSubChunkIndex
#include "../Packets/BlockHash.h"
#include <cstdio>
#include <iostream>
#include <set>

map<tuple<int32_t, int32_t, int32_t>, BlockEdit> g_blockEdits;
static string g_editsPath;

// Chunks that contain at least one edit. chunkHasEdits() is asked for every chunk sent to
// a player, so it must not scan all edits each time.
static set<pair<int32_t, int32_t>> g_editedChunks;
static inline int32_t chunkCoord(int32_t blockCoord) { return blockCoord >> 4; }   // floor for negatives too

int32_t defaultBlockHash(const string& name) {
    if (name == "minecraft:bedrock")
        return computeBlockHash(name, {{"infiniburn_bit", BlockStateValue::ofByte(0)}});
    return computeBlockHash(name, {});
}

static void appendToLog(int32_t x, int32_t y, int32_t z, const BlockEdit& e) {
    if (g_editsPath.empty()) return;
    FILE* f = fopen(g_editsPath.c_str(), "ab");
    if (!f) return;
    int32_t head[4] = {x, y, z, e.hash};
    uint16_t len = (uint16_t)e.name.size();
    fwrite(head, sizeof(head), 1, f);
    fwrite(&len, sizeof(len), 1, f);
    fwrite(e.name.data(), 1, len, f);
    fclose(f);
}

void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName, int32_t hash) {
    BlockEdit e{blockName, hash};
    g_blockEdits[{x, y, z}] = e;
    g_editedChunks.insert({chunkCoord(x), chunkCoord(z)});
    appendToLog(x, y, z, e);
    gravityNoteEdit(x, y, z);    // queue a sand/gravel/... support check for this cell (see Gravity.h)
}

void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName) {
    recordBlockEdit(x, y, z, blockName, defaultBlockHash(blockName));
}

// Rewrites the log so it holds exactly one record per edited block (atomically: temp file,
// then rename). Used after loading when the log has redundant or damaged records.
static bool rewriteLog() {
    const string tmp = g_editsPath + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    for (const auto& entry : g_blockEdits) {
        int32_t head[4] = {get<0>(entry.first), get<1>(entry.first), get<2>(entry.first), entry.second.hash};
        uint16_t len = (uint16_t)entry.second.name.size();
        ok = ok && fwrite(head, sizeof(head), 1, f) == 1 && fwrite(&len, sizeof(len), 1, f) == 1 &&
             (len == 0 || fwrite(entry.second.name.data(), 1, len, f) == len);
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok || !replaceFile(tmp, g_editsPath)) { removeFile(tmp); return false; }
    return true;
}

void loadBlockEdits(const string& worldPath) {
    g_editsPath = worldPath + "/block_edits.bin";
    g_blockEdits.clear();
    g_editedChunks.clear();
    FILE* f = fopen(g_editsPath.c_str(), "rb");
    if (!f) return;
    size_t records = 0;
    long lastGood = 0;            // file offset just after the last COMPLETE record
    int32_t head[4];
    uint16_t len;
    for (;;) {
        if (fread(head, sizeof(head), 1, f) != 1) break;
        if (fread(&len, sizeof(len), 1, f) != 1) break;
        string name(len, '\0');
        if (len && fread(&name[0], 1, len, f) != len) break;
        g_blockEdits[{head[0], head[1], head[2]}] = BlockEdit{name, head[3]};
        g_editedChunks.insert({chunkCoord(head[0]), chunkCoord(head[2])});
        records++;
        lastGood = ftell(f);
    }
    // A clean file ends exactly at a record boundary; anything after it is a half-written record.
    fseek(f, 0, SEEK_END);
    const bool damaged = (ftell(f) != lastGood);
    fclose(f);
    std::cout << "[World] Loaded " << g_blockEdits.size() << " saved block edits from " << g_editsPath << "\n";

    // Without this, new edits would be appended AFTER a half-written record and every later
    // read would be misaligned. Also squeezes out superseded records (break/place/break ...).
    if (damaged || records > g_blockEdits.size()) {
        if (rewriteLog())
            std::cout << "[World] Compacted block_edits.bin (" << records << " records -> " << g_blockEdits.size()
                      << (damaged ? ", repaired a damaged tail" : "") << ")\n";
        else
            std::cout << "[World] WARNING: could not compact " << g_editsPath << "\n";
    }
}

bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName, int32_t& outHash) {
    auto it = g_blockEdits.find({x, y, z});
    if (it == g_blockEdits.end()) return false;
    outName = it->second.name;
    outHash = it->second.hash;
    return true;
}

bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName) {
    int32_t h;
    return blockEditAt(x, y, z, outName, h);
}

bool chunkHasEdits(int32_t chunkX, int32_t chunkZ) {
    return g_editedChunks.count({chunkX, chunkZ}) != 0;
}

string trueBlockAt(int32_t x, int32_t y, int32_t z) {
    string n; int32_t h;
    if (blockEditAt(x, y, z, n, h)) return n;
    const int32_t localY = y - static_cast<int32_t>(kTerrainSubChunkIndex) * 16;
    if (localY < 0 || localY > 15) return "minecraft:air";
    if (localY == 0) return "minecraft:bedrock";
    if (localY <= 2) return "minecraft:dirt";
    if (localY == 3) return "minecraft:grass_block";
    return "minecraft:air";
}

int32_t trueBlockHashAt(int32_t x, int32_t y, int32_t z) {
    string n; int32_t h;
    if (blockEditAt(x, y, z, n, h)) return h;
    return defaultBlockHash(trueBlockAt(x, y, z));
}
