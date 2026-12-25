#include "WorldEdits.h"
#include <vector>
#include "Gravity.h"
#include "Liquids.h"
#include "ImportedWorld.h"
#include "WorldState.h"
#include "../Server/FileUtil.h"
#include "../Packets/LevelChunkPacket.h" // kTerrainSubChunkIndex
#include "../Packets/BlockHash.h"
#include <cstdio>
#include <iostream>
#include <set>

map<tuple<int32_t, int32_t, int32_t>, BlockEdit> g_dimensionEdits[kDimensionCount];
static string g_editsPaths[kDimensionCount];

// Chunks that contain at least one edit. chunkHasEdits() is asked for every chunk sent to
// a player, so it must not scan all edits each time.
static set<pair<int32_t, int32_t>> g_editedChunkSets[kDimensionCount];
static inline int32_t chunkCoord(int32_t blockCoord) { return blockCoord >> 4; }   // floor for negatives too

int32_t defaultBlockHash(const string& name) {
    if (name == "minecraft:bedrock")
        return computeBlockHash(name, {{"infiniburn_bit", BlockStateValue::ofByte(0)}});
    return computeBlockHash(name, {});
}

// While a batch is open (liquid flow edits many blocks per tick) the log stays open instead of being reopened per edit.
static FILE* g_batchLogs[kDimensionCount] = {};
static int g_batchDepth = 0;

void beginEditBatch() { g_batchDepth++; }
void endEditBatch() {
    if (g_batchDepth == 0 || --g_batchDepth > 0) return;
    for (FILE*& f : g_batchLogs)
        if (f) { fclose(f); f = nullptr; }
}

static void appendToLog(int32_t x, int32_t y, int32_t z, const BlockEdit& e) {
    const string& g_editsPath = g_editsPaths[currentDimension()];
    FILE*& g_batchLog = g_batchLogs[currentDimension()];
    if (g_editsPath.empty()) return;
    FILE* f = g_batchLog;
    if (!f) {
        f = fopen(g_editsPath.c_str(), "ab");
        if (!f) return;
        if (g_batchDepth > 0) g_batchLog = f;
    }
    int32_t head[4] = {x, y, z, e.hash};
    uint16_t len = (uint16_t)e.name.size();
    fwrite(head, sizeof(head), 1, f);
    fwrite(&len, sizeof(len), 1, f);
    fwrite(e.name.data(), 1, len, f);
    if (f != g_batchLog) fclose(f);
}

static vector<BlockChangeHook> g_changeHooks;
static int g_keepEntity = 0;
void addBlockChangeHook(BlockChangeHook hook) { g_changeHooks.push_back(std::move(hook)); }
KeepBlockEntity::KeepBlockEntity() { g_keepEntity++; }
KeepBlockEntity::~KeepBlockEntity() { g_keepEntity--; }

void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName, int32_t hash) {
    if (!g_changeHooks.empty() && g_keepEntity == 0) {
        const string oldName = trueBlockAt(x, y, z);
        if (oldName != blockName)
            for (const BlockChangeHook& hook : g_changeHooks) hook(currentDimension(), x, y, z, oldName, blockName);
    }
    liquid::beforeBlockEdit(x, y, z, blockName);   // water inside the old block, water around a new one
    BlockEdit e{blockName, hash};
    blockEdits()[{x, y, z}] = e;
    g_editedChunkSets[currentDimension()].insert({chunkCoord(x), chunkCoord(z)});
    appendToLog(x, y, z, e);
    if (g_keepEntity == 0) removeBlockData(currentDimension(), x, y, z);   // the old block's data goes with it
    gravityNoteEdit(x, y, z);    // queue a sand/gravel/... support check for this cell (see Gravity.h)
    liquid::noteBlockEdit(x, y, z);   // liquids next to this cell may now flow or dry up (see Liquids.h)
}

void recordBlockEdit(int32_t x, int32_t y, int32_t z, const string& blockName) {
    recordBlockEdit(x, y, z, blockName, defaultBlockHash(blockName));
}

// Rewrites the log so it holds exactly one record per edited block (atomically: temp file,
// then rename). Used after loading when the log has redundant or damaged records.
static bool rewriteLog() {
    const string& g_editsPath = g_editsPaths[currentDimension()];
    const string tmp = g_editsPath + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    for (const auto& entry : blockEdits()) {
        int32_t head[4] = {get<0>(entry.first), get<1>(entry.first), get<2>(entry.first), entry.second.hash};
        uint16_t len = (uint16_t)entry.second.name.size();
        ok = ok && fwrite(head, sizeof(head), 1, f) == 1 && fwrite(&len, sizeof(len), 1, f) == 1 &&
             (len == 0 || fwrite(entry.second.name.data(), 1, len, f) == len);
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok || !replaceFile(tmp, g_editsPath)) { removeFile(tmp); return false; }
    return true;
}

static void loadDimensionEdits();

void loadBlockEdits(const string& worldPath) {
    for (int d = 0; d < kDimensionCount; d++) {
        DimensionScope scope(d);
        const string dir = dimensionDir(worldPath, d);
        makeDirs(dir);
        g_editsPaths[d] = dir + "/block_edits.bin";
        loadDimensionEdits();
    }
}

static void loadDimensionEdits() {
    const string& g_editsPath = g_editsPaths[currentDimension()];
    blockEdits().clear();
    g_editedChunkSets[currentDimension()].clear();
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
        blockEdits()[{head[0], head[1], head[2]}] = BlockEdit{name, head[3]};
        g_editedChunkSets[currentDimension()].insert({chunkCoord(head[0]), chunkCoord(head[2])});
        records++;
        lastGood = ftell(f);
    }
    // A clean file ends exactly at a record boundary; anything after it is a half-written record.
    fseek(f, 0, SEEK_END);
    const bool damaged = (ftell(f) != lastGood);
    fclose(f);
    std::cout << "[World] Loaded " << blockEdits().size() << " saved block edits from " << g_editsPath << "\n";

    // Without this, new edits would be appended AFTER a half-written record and every later
    // read would be misaligned. Also squeezes out superseded records (break/place/break ...).
    if (damaged || records > blockEdits().size()) {
        if (rewriteLog())
            std::cout << "[World] Compacted block_edits.bin (" << records << " records -> " << blockEdits().size()
                      << (damaged ? ", repaired a damaged tail" : "") << ")\n";
        else
            std::cout << "[World] WARNING: could not compact " << g_editsPath << "\n";
    }
}

bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName, int32_t& outHash) {
    auto it = blockEdits().find({x, y, z});
    if (it == blockEdits().end()) return false;
    outName = it->second.name;
    outHash = it->second.hash;
    return true;
}

bool blockEditAt(int32_t x, int32_t y, int32_t z, string& outName) {
    int32_t h;
    return blockEditAt(x, y, z, outName, h);
}

bool chunkHasEdits(int32_t chunkX, int32_t chunkZ) {
    return g_editedChunkSets[currentDimension()].count({chunkX, chunkZ}) != 0;
}

string trueBlockAt(int32_t x, int32_t y, int32_t z) {
    string n; int32_t h;
    if (blockEditAt(x, y, z, n, h)) return n;
    if (importedWorldActive() || currentDimension() != kOverworld) { importedBlockAt(x, y, z, n, h); return n; }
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
    if (importedWorldActive() || currentDimension() != kOverworld) { importedBlockAt(x, y, z, n, h); return h; }
    return defaultBlockHash(trueBlockAt(x, y, z));
}
