// Biome loading tests: every on-disk biome format, damaged data, unknown ids, and the exact network bytes.
// Optional: test_biomes <map.mcworld|folder> loads a real map and checks every chunk's biome column.
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/MapReader.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static void le(string& s, uint64_t v, int n) { for (int i = 0; i < n; i++) s += char(v >> (8 * i)); }
static void var(string& s, uint64_t v) { while (v >= 128) { s += char(v | 128); v >>= 7; } s += char(v); }
static string key(int x, int z, int tag, int sub = 1000) {
    string k; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); k += char(tag);
    if (sub != 1000) k += char(sub);
    return k;
}

static void writeWorld(const fs::path& dir, const vector<pair<string, string>>& records) {
    fs::create_directories(dir / "db");
    string batch;
    le(batch, 1, 8);
    le(batch, records.size(), 4);
    for (auto& [k, v] : records) { batch += '\x01'; var(batch, k.size()); batch += k; var(batch, v.size()); batch += v; }
    ofstream f(dir / "db" / "000001.log", ios::binary);
    for (size_t p = 0; p < batch.size();) {
        const size_t pos = size_t(f.tellp()), left = 32768 - pos % 32768;
        if (left < 7) { f << string(left, '\0'); continue; }
        const size_t n = min(left - 7, batch.size() - p);
        const bool first = p == 0, last = p + n == batch.size();
        string h; le(h, 0, 4); le(h, n, 2); h += char(first && last ? 1 : first ? 2 : last ? 4 : 3);
        f << h << batch.substr(p, n);
        p += n;
    }
}

// A persisted biome storage with the given per-position ids (4096, index x<<8|z<<4|y).
static string storage(const vector<int>& ids) {
    vector<int> palette;
    for (int id : ids) if (find(palette.begin(), palette.end(), id) == palette.end()) palette.push_back(id);
    string s;
    if (palette.size() == 1) { s += '\x01'; le(s, uint32_t(palette[0]), 4); return s; } // 0 bits: no count
    int bits = 1;
    while ((1u << bits) < palette.size()) bits++;
    if (bits == 7) bits = 8; else if (bits > 8) bits = 16;
    const int per = 32 / bits;
    s += char(bits << 1); // persisted: runtime flag clear
    for (int w = 0; w < 4096; w += per) {
        uint32_t word = 0;
        for (int j = 0; j < per && w + j < 4096; j++) {
            const int idx = int(find(palette.begin(), palette.end(), ids[size_t(w + j)]) - palette.begin());
            word |= uint32_t(idx) << (j * bits);
        }
        le(s, word, 4);
    }
    le(s, palette.size(), 4);
    for (int id : palette) le(s, uint32_t(id), 4);
    return s;
}

// What a client reads back from appendImportedBiomes(): 24 section storages as ids.
static bool readZigzag(const vector<uint8_t>& b, size_t& o, int32_t& v) {
    uint32_t u = 0; int shift = 0;
    for (;; shift += 7) {
        if (o >= b.size() || shift > 28) return false;
        const uint8_t c = b[o++];
        u |= uint32_t(c & 0x7F) << shift;
        if (!(c & 0x80)) break;
    }
    v = int32_t(u >> 1) ^ -int32_t(u & 1);
    return true;
}
static bool decodeNetwork(const vector<uint8_t>& b, vector<vector<int>>& out, size_t* used = nullptr) {
    size_t o = 0;
    out.clear();
    for (int s = 0; s < 24; s++) {
        if (o >= b.size()) return false;
        const uint8_t h = b[o++];
        if (h == 0xFF) { if (out.empty()) return false; out.push_back(out.back()); continue; }
        if (!(h & 1)) return false; // must carry the network flag
        const int bits = h >> 1;
        vector<int> ids(4096, 0);
        if (bits == 0) { int32_t v; if (!readZigzag(b, o, v)) return false; ids.assign(4096, v); out.push_back(ids); continue; }
        if (!(bits <= 6 || bits == 8 || bits == 16)) return false;
        const int per = 32 / bits, words = (4096 + per - 1) / per;
        const size_t at = o;
        o += size_t(words) * 4;
        int32_t count;
        if (o > b.size() || !readZigzag(b, o, count) || count < 1) return false;
        vector<int32_t> palette;
        palette.resize(size_t(count));
        for (auto& p : palette) if (!readZigzag(b, o, p)) return false;
        for (int i = 0; i < 4096; i++) {
            const uint32_t w = b[at + size_t(i / per) * 4] | b[at + size_t(i / per) * 4 + 1] << 8 | b[at + size_t(i / per) * 4 + 2] << 16 |
                               uint32_t(b[at + size_t(i / per) * 4 + 3]) << 24;
            const uint32_t v = (w >> ((i % per) * bits)) & ((1u << bits) - 1);
            if (v >= palette.size()) return false;
            ids[size_t(i)] = palette[v];
        }
        out.push_back(ids);
    }
    if (used) *used = o;
    return o == b.size();
}

static int at(int x, int y, int z) { return x << 8 | z << 4 | y; }
static const string kSub("\x08\x00", 2); // empty version-8 sub-chunk: only makes the column exist

static void synthetic(const fs::path& dir) {
    vector<pair<string, string>> rec;
    auto column = [&](int x) { rec.push_back({key(x, 0, 0x2F, 0), kSub}); };

    // (0,0) Data3D: section 0 split by x (forest 4 / swamp 6), section 1 the same, section 2 uniform desert (2),
    // section 3 uses 9 distinct biomes (4-bit storage), the rest repeats via the "same" marker.
    {
        column(0);
        string d(512, '\0');
        vector<int> a(4096), many(4096);
        for (int x = 0; x < 16; x++) for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) {
            a[size_t(at(x, y, z))] = x < 8 ? 4 : 6;
            many[size_t(at(x, y, z))] = (x + z) % 9 == 0 ? 5 : (x + z) % 9 == 1 ? 12 : (x + z) % 9 + 20 - 2;
        }
        // note: ids above (20..27) are all vanilla; 12 = ice_plains, 5 = taiga
        d += storage(a);
        d += '\xFF';
        d += storage(vector<int>(4096, 2));
        d += storage(many);
        rec.push_back({key(0, 0, 0x2B), d});
    }
    // (1,0) Data2D: biome 2 (desert) only at x=3,z=0 and 5 (taiga) at x=0,z=7, the rest plains; indexed z*16+x
    {
        column(1);
        string d(512, '\0');
        string biomes(256, char(1));
        biomes[0 * 16 + 3] = char(2);
        biomes[7 * 16 + 0] = char(5);
        rec.push_back({key(1, 0, 0x2D), d + biomes});
    }
    // (2,0) Data2DLegacy: 4 bytes per column, id first then RGB
    {
        column(2);
        string d(512, '\0');
        for (int i = 0; i < 256; i++) { d += char(i == 17 ? 21 : 7); d += "\x11\x22\x33"; } // jungle at x=1,z=1, rest river
        rec.push_back({key(2, 0, 0x2E), d});
    }
    // (3,0) pre-1.0 terrain record: blocks, data, light, heights, then 256 x (id, r, g, b)
    {
        string d(32768 + 3 * 16384 + 256, '\0');
        for (int i = 0; i < 256; i++) { d += char(i == 5 ? 40 : 3); d += "\x01\x02\x03"; } // warm ocean at x=5,z=0; hills elsewhere
        rec.push_back({key(3, 0, 0x30), d});
    }
    // (4,0) no biome data at all
    column(4);
    // (5,0) Data3D that is cut off in its first storage, Data2D valid -> falls back to the 2D data
    {
        column(5);
        string d(512, '\0');
        d += '\x03'; d += string(20, '\xFF');
        rec.push_back({key(5, 0, 0x2B), d});
        rec.push_back({key(5, 0, 0x2D), string(512, '\0') + string(256, char(13))});
    }
    // (6,0) ids the client does not know: 200 and 255 -> plains, and a known one next to them
    {
        column(6);
        string biomes(256, char(200));
        biomes[1] = char(255);
        biomes[2] = char(24);
        rec.push_back({key(6, 0, 0x2D), string(512, '\0') + biomes});
    }
    // (7,0) biome data without any block data: must not become a chunk
    rec.push_back({key(7, 0, 0x2D), string(512, '\0') + string(256, char(1))});
    // (8,0) damaged second storage: keeps the first, repeats it
    {
        column(8);
        string d(512, '\0');
        d += storage(vector<int>(4096, 35));
        d += '\x0D'; // 6 bits, but the data stops here
        rec.push_back({key(8, 0, 0x2B), d});
    }
    // (9,0) 16 distinct biomes in one section (4 bits) incl. high mutated ids
    {
        column(9);
        const int ids[16] = {0, 1, 2, 3, 4, 5, 6, 7, 129, 130, 132, 149, 165, 182, 187, 193};
        vector<int> a(4096);
        for (int i = 0; i < 4096; i++) a[size_t(i)] = ids[(i >> 4) & 15];
        rec.push_back({key(9, 0, 0x2B), string(512, '\0') + storage(a)});
    }
    writeWorld(dir, rec);
    loadImportedWorld(dir.string());

    vector<vector<int>> g;
    vector<uint8_t> out;

    // Data3D
    // Section 0 is y -64..-49, section 1 -48..-33, and so on.
    CHECK(importedBiomeAt(0, -64, 0) == 4 && importedBiomeAt(7, -49, 3) == 4);
    CHECK(importedBiomeAt(8, -64, 0) == 6 && importedBiomeAt(15, -49, 15) == 6);
    CHECK(importedBiomeAt(0, -48, 0) == 4 && importedBiomeAt(9, -33, 5) == 6); // "same as previous"
    CHECK(importedBiomeAt(4, -20, 4) == 2);                                    // uniform storage
    CHECK(importedBiomeAt(0, -16, 0) == 5 && importedBiomeAt(1, -16, 0) == 12); // 4-bit storage
    CHECK(importedBiomeAt(0, 200, 0) == 5 && importedBiomeAt(1, 319, 0) == 12); // sections above repeat the last
    CHECK(importedBiomeAt(0, -65, 0) == -1 && importedBiomeAt(0, 320, 0) == -1 && importedBiomeAt(1000, 0, 1000) == -1);
    appendImportedBiomes(out, 0, 0);
    CHECK(decodeNetwork(out, g));
    CHECK(g.size() == 24 && g[0][size_t(at(0, 0, 0))] == 4 && g[0][size_t(at(8, 5, 2))] == 6);
    CHECK(g.size() == 24 && g[2][size_t(at(3, 3, 3))] == 2 && g[3][size_t(at(1, 0, 0))] == 12);
    CHECK(!out.empty() && out[out.size() - 1] == 0xFF); // trailing sections collapse to "same"

    // Data2D: index z*16 + x
    CHECK(importedBiomeAt(16 + 3, 10, 0) == 2);
    CHECK(importedBiomeAt(16 + 0, 10, 7) == 5);
    CHECK(importedBiomeAt(16 + 7, 10, 0) == 1 && importedBiomeAt(16 + 3, 10, 7) == 1); // not x*16+z
    CHECK(importedBiomeAt(16 + 3, 250, 0) == 2 && importedBiomeAt(16 + 3, -64, 0) == 2);  // same at every height
    out.clear(); appendImportedBiomes(out, 1, 0);
    CHECK(decodeNetwork(out, g) && g[0][size_t(at(3, 0, 0))] == 2 && g[23][size_t(at(0, 15, 7))] == 5 && g[11][size_t(at(9, 9, 9))] == 1);
    CHECK(out.size() > 10 && out.back() == 0xFF);

    // Data2DLegacy and pre-1.0 terrain
    CHECK(importedBiomeAt(32 + 1, 0, 1) == 21 && importedBiomeAt(32 + 2, 0, 1) == 7 && importedBiomeAt(32, 0, 0) == 7);
    CHECK(importedBiomeAt(48 + 5, 0, 0) == 40 && importedBiomeAt(48 + 6, 0, 0) == 3 && importedBiomeAt(48, 100, 9) == 3);

    // No biome data / damaged / unknown ids -> plains or a fallback, never garbage
    CHECK(importedBiomeAt(64, 0, 0) == 1 && importedBiomeAt(79, 400, 15) == -1);
    out.clear(); appendImportedBiomes(out, 4, 0);
    CHECK(decodeNetwork(out, g) && g[0][0] == 1 && g[23][4095] == 1);
    CHECK(importedBiomeAt(80, 0, 0) == 13);                       // damaged 3D -> 2D data
    CHECK(importedBiomeAt(96, 0, 0) == 1 && importedBiomeAt(97, 0, 0) == 1); // 200, 255 -> plains
    CHECK(importedBiomeAt(98, 0, 0) == 24);
    out.clear(); appendImportedBiomes(out, 6, 0);
    CHECK(decodeNetwork(out, g));
    for (auto& s : g) for (int id : s) if (id != 1 && id != 24) { CHECK(false); break; }
    CHECK(importedBiomeAt(112, 0, 0) == -1);                      // biome record alone is not a chunk
    vector<pair<int32_t, int32_t>> nearChunks;
    importedNearestChunks(0, 0, 100, nearChunks);
    CHECK(nearChunks.size() == 9 && find(nearChunks.begin(), nearChunks.end(), make_pair(7, 0)) == nearChunks.end());
    CHECK(importedBiomeAt(128, 0, 0) == 35 && importedBiomeAt(128, 20, 0) == 35 && importedBiomeAt(128, 400, 15) == -1);
    out.clear(); appendImportedBiomes(out, 8, 0);
    CHECK(decodeNetwork(out, g));
    int seen = 0;
    for (int y = -64; y < -48; y++) { CHECK(importedBiomeAt(144, y, 0) == 0); seen++; } // (9,0): id depends on z only
    CHECK(importedBiomeAt(144, -64, 0) == 0 && importedBiomeAt(144, -64, 1) == 1 && importedBiomeAt(144, -64, 8) == 129 &&
          importedBiomeAt(144, -64, 13) == 182 && importedBiomeAt(144, -64, 15) == 193 && importedBiomeAt(150, -49, 12) == 165);
    out.clear(); appendImportedBiomes(out, 9, 0);
    CHECK(decodeNetwork(out, g) && g[0][size_t(at(2, 4, 13))] == 182 && g[5][size_t(at(2, 4, 13))] == 182);
    (void)seen;
}

int main(int argc, char** argv) {
    const fs::path tmp = fs::temp_directory_path() / "lbcore_biome_test";
    fs::remove_all(tmp);
    synthetic(tmp);
    fs::remove_all(tmp);

    if (argc > 1) {
        loadImportedWorld(argv[1]);
        vector<string> warnings;
        const auto records = readChunkRecords(readMapFiles(argv[1]), warnings);
        set<pair<int32_t, int32_t>> columns;
        for (auto& [k, v] : records) {
            if (k.size() != 10 || uint8_t(k[8]) != 0x2F) continue;
            int32_t x, z; memcpy(&x, k.data(), 4); memcpy(&z, k.data() + 4, 4);
            columns.insert({x, z});
        }
        map<int, size_t> blocksPerBiome;
        size_t bytes = 0, bad = 0, yRuns = 0, yRunsUniform = 0;
        for (auto& c : columns) {
            vector<uint8_t> out;
            appendImportedBiomes(out, c.first, c.second);
            vector<vector<int>> g;
            if (!decodeNetwork(out, g)) { bad++; continue; }
            bytes += out.size();
            for (int s = 0; s < 24; s++) {
                for (int i = 0; i < 4096; i += 16) { // y is the fastest axis: 16 in a row share a biome
                    yRuns++;
                    bool same = true;
                    for (int j = 1; j < 16; j++) same = same && g[size_t(s)][size_t(i + j)] == g[size_t(s)][size_t(i)];
                    yRunsUniform += same;
                }
                for (int id : g[size_t(s)]) blocksPerBiome[id]++;
                // The reader must agree with what was sent.
                const int i = (s * 7919 + 13) % 4096;
                CHECK(importedBiomeAt(c.first * 16 + (i >> 8), s * 16 - 64 + (i & 15), c.second * 16 + (i >> 4 & 15)) == g[size_t(s)][size_t(i)]);
            }
        }
        printf("%zu chunks, %zu unreadable biome columns, %zu network bytes; biome ids in use:", columns.size(), bad, bytes);
        for (auto& [id, n] : blocksPerBiome) printf(" %d(x%zu)", id, n);
        printf("\nsections where 16-block vertical runs share a biome: %zu of %zu\n", yRunsUniform, yRuns);
        CHECK(bad == 0);
    }
    printf(failures ? "%d FAILURES\n" : "biome tests passed\n", failures);
    return failures != 0;
}
