#include "MapData.h"
#include "../World/Dimension.h"
#include "../World/ImportedWorld.h"
#include "../World/NbtTree.h"
#include "../World/WorldEdits.h"
#include "../World/WorldState.h"
#include "../Packets/LevelChunkPacket.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <system_error>

using namespace std;
namespace fs = std::filesystem;

namespace maps {
namespace {

string g_dir;                                    // <state folder>/maps, "" until load()
int64_t g_next = 1;
map<int64_t, unique_ptr<MapInfo>> g_maps;
set<int64_t> g_unsaved;

struct Job {
    int64_t id = 0;
    int row = 0;
    array<uint8_t, kPixels> colors{};            // the new picture, swapped in when complete
    array<int, kSize> northHeight{};             // heights of the previous row
};
deque<unique_ptr<Job>> g_jobs;

string fileOf(int64_t id) { return g_dir + "/map_" + to_string(id) + ".nbt"; }

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }

void save(const MapInfo& m) {
    if (g_dir.empty()) return;
    Tag root; root.type = 10;
    root.fields["id"] = num(4, m.id);
    root.fields["scale"] = num(3, m.scale);
    root.fields["x"] = num(3, m.centerX);
    root.fields["z"] = num(3, m.centerZ);
    root.fields["dimension"] = num(3, m.dimension);
    root.fields["locked"] = num(1, m.locked ? 1 : 0);
    root.fields["rendered"] = num(1, m.rendered ? 1 : 0);
    Tag c; c.type = 7; c.s.assign(reinterpret_cast<const char*>(m.colors.data()), m.colors.size());
    root.fields["colors"] = std::move(c);
    if (writeNbtFile(fileOf(m.id), root)) { g_unsaved.erase(m.id); return; }
    g_unsaved.insert(m.id);
    cout << "[Maps] WARNING: could not save map " << m.id << " in " << g_dir << "\n";
}

bool loadOne(const string& path) {
    Tag root;
    if (!readNbtFile(path, root)) return false;
    const Tag *id = root.get("id"), *scale = root.get("scale"), *x = root.get("x"), *z = root.get("z"), *col = root.get("colors");
    if (!id || !scale || !x || !z || !col || col->type != 7 || col->s.size() != size_t(kPixels) || id->i <= 0 ||
        scale->i < 0 || scale->i > kMaxScale) return false;
    auto m = make_unique<MapInfo>();
    m->id = id->i;
    m->scale = int(scale->i);
    m->centerX = int32_t(x->i);
    m->centerZ = int32_t(z->i);
    if (const Tag* d = root.get("dimension")) m->dimension = validDimension(int(d->i));
    if (const Tag* l = root.get("locked")) m->locked = l->i != 0;
    if (const Tag* r = root.get("rendered")) m->rendered = r->i != 0;
    memcpy(m->colors.data(), col->s.data(), kPixels);
    const int64_t key = m->id;
    g_maps[key] = std::move(m);
    return true;
}

// ---- reading the world ----
// Columns this step decoded itself are dropped again afterwards: a zoomed-out map covers thousands of chunks, far
// more than a phone can keep in memory.
set<pair<int32_t, int32_t>> g_borrowed, g_seen;

void borrow(int32_t cx, int32_t cz) {
    if (g_seen.insert({cx, cz}).second && !importedColumnCached(cx, cz)) g_borrowed.insert({cx, cz});
}
void giveBack() {
    for (const auto& c : g_borrowed) importedDropColumn(c.first, c.second);
    g_borrowed.clear();
    g_seen.clear();
}

// Colour and height of the highest visible block of a column (of currentDimension()). 0 when there is none.
uint8_t sample(int32_t x, int32_t z, int& height) {
    const bool fromMap = importedWorldActive() || currentDimension() != kOverworld;
    const int32_t cx = x >> 4, cz = z >> 4;
    int top = dimensionMaxY();
    if (!chunkHasEdits(cx, cz)) {
        if (fromMap) { borrow(cx, cz); top = min(top, importedTopSubChunk(cx, cz) * 16 + 15); }
        else top = kTerrainSubChunkIndex * 16 + 15;
    } else if (fromMap) borrow(cx, cz);
    // Under the Nether's roof: go down to the first air before looking for the ground.
    bool underRoof = currentDimension() == kNether;
    string name;
    for (int y = top; y >= dimensionMinY(); y--) {
        int32_t hash;
        if (!blockEditAt(x, y, z, name)) {
            if (fromMap) importedRawBlockAt(x, y, z, name, hash);
            else name = trueBlockAt(x, y, z);
        }
        const uint8_t base = baseColorFor(name);
        if (underRoof) { if (name == "minecraft:air") underRoof = false; continue; }
        if (base) { height = y; return base; }
    }
    height = dimensionMinY();
    return 0;
}

void renderRow(const MapInfo& m, Job& j) {
    DimensionScope scope(m.dimension);
    const int step = 1 << m.scale;
    const int64_t x0 = int64_t(m.centerX) - 64 * step, z = int64_t(m.centerZ) - 64 * step + int64_t(j.row) * step;
    for (int px = 0; px < kSize; px++) {
        int h = 0;
        const uint8_t base = sample(int32_t(x0 + int64_t(px) * step), int32_t(z), h);
        const int north = j.row == 0 ? h : j.northHeight[px];
        const int shade = h > north ? 2 : h < north ? 0 : 1;
        j.colors[size_t(j.row) * kSize + px] = base ? uint8_t(base * 4 + shade) : 0;
        j.northHeight[px] = h;
    }
    j.row++;
}

bool has(const string& n, const char* part) { return n.find(part) != string::npos; }

struct Rgb { uint8_t base, r, g, b; };
// Vanilla's base colour numbers (only the ones used here).
constexpr Rgb kColors[] = {{1, 127, 178, 56}, {2, 247, 233, 163}, {4, 255, 0, 0}, {5, 160, 160, 255}, {7, 0, 124, 0},
                           {8, 255, 255, 255}, {10, 151, 109, 77}, {11, 112, 112, 112}, {12, 64, 64, 255},
                           {13, 143, 119, 72}, {15, 216, 127, 51}, {35, 112, 2, 0}};

}  // namespace

uint8_t baseColorFor(const string& name) {
    const string n = name.rfind("minecraft:", 0) == 0 ? name.substr(10) : name;
    if (n == "air" || n == "cave_air" || n == "void_air" || n == "barrier" || n == "structure_void" || has(n, "light_block") ||
        n == "glass" || n == "glass_pane") return 0;
    if (has(n, "water") || has(n, "seagrass") || has(n, "kelp") || n == "bubble_column") return 12;
    if (has(n, "lava") || has(n, "magma")) return 15;
    if (n == "fire" || n == "tnt" || n == "redstone_block") return 4;
    if (has(n, "snow")) return 8;
    if (has(n, "ice")) return 5;
    if (has(n, "netherrack") || has(n, "nether_") || has(n, "crimson")) return 35;
    if (has(n, "end_stone") || has(n, "end_brick") || has(n, "sand") || has(n, "glowstone")) return 2;
    if (has(n, "dirt") || has(n, "mud") || has(n, "farmland") || has(n, "path") || has(n, "podzol")) return 10;
    if (has(n, "leaves") || has(n, "sapling") || has(n, "cactus") || has(n, "bamboo") || has(n, "vine")) return 7;
    if (has(n, "grass") || has(n, "moss_") || has(n, "fern")) return 1;
    if (has(n, "planks") || has(n, "log") || has(n, "wood") || has(n, "fence") || has(n, "oak") || has(n, "spruce") ||
        has(n, "birch") || has(n, "jungle") || has(n, "acacia")) return 13;
    return 11;                                   // stone and everything unknown
}

uint32_t rgba(uint8_t c) {
    if (c / 4 == 0) return 0;
    static const int kShade[4] = {180, 220, 255, 135};
    Rgb col = {11, 112, 112, 112};
    for (const Rgb& k : kColors) if (k.base == c / 4) col = k;
    const int m = kShade[c & 3];
    return uint32_t(col.r * m / 255) | uint32_t(col.g * m / 255) << 8 | uint32_t(col.b * m / 255) << 16 | 0xFF000000u;
}

void load(const string& stateDir) {
    g_maps.clear();
    g_jobs.clear();
    g_unsaved.clear();
    g_next = 1;
    g_dir = stateDir + "/maps";
    error_code ec;
    fs::create_directories(g_dir, ec);
    if (ec) cout << "[Maps] WARNING: cannot create " << g_dir << ": " << ec.message() << "\n";
    int64_t stored = 0;
    { ifstream f(g_dir + "/next_id.txt"); if (f && !(f >> stored)) { stored = 0; cout << "[Maps] WARNING: next_id.txt is damaged\n"; } }
    g_next = max<int64_t>(1, stored);
    vector<string> files;
    for (fs::directory_iterator it(g_dir, ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path().filename().string());
    for (const string& name : files) {
        if (name.rfind("map_", 0) != 0) continue;
        // Even a damaged file blocks its id.
        try { const long long id = stoll(name.substr(4)); if (id > 0 && id < INT64_MAX) g_next = max<int64_t>(g_next, id + 1); }
        catch (const exception&) { continue; }
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".nbt") != 0) continue;
        try {
            if (!loadOne(g_dir + "/" + name)) cout << "[Maps] skipped damaged map file " << name << "\n";
        } catch (const exception& e) { cout << "[Maps] skipped map file " << name << ": " << e.what() << "\n"; }
    }
    for (const auto& kv : g_maps) if (!kv.second->rendered) queueRender(kv.first);
    if (!g_maps.empty()) cout << "[Maps] loaded " << g_maps.size() << " map(s)\n";
}

void saveAll() {
    const vector<int64_t> ids(g_unsaved.begin(), g_unsaved.end());
    for (int64_t id : ids) if (const MapInfo* m = find(id)) save(*m);
}

int64_t reserveId() {
    if (g_dir.empty()) { cout << "[Maps] map storage is not loaded; no new map\n"; return 0; }
    const string path = g_dir + "/next_id.txt", tmp = path + ".tmp";
    {
        ofstream f(tmp, ios::trunc);
        f << g_next + 1 << "\n";
        f.flush();
        if (!f) { cout << "[Maps] WARNING: cannot write " << tmp << "; no new map\n"; return 0; }
    }
    error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) { fs::remove(path, ec); fs::rename(tmp, path, ec); }
    if (ec) { cout << "[Maps] WARNING: cannot replace " << path << "; no new map\n"; return 0; }
    return g_next++;
}

MapInfo* add(const MapSpec& spec) {
    if (spec.id <= 0) return nullptr;
    auto m = make_unique<MapInfo>();
    static_cast<MapSpec&>(*m) = spec;
    MapInfo* p = m.get();
    g_maps[spec.id] = std::move(m);
    save(*p);
    queueRender(spec.id);
    return p;
}

MapInfo* find(int64_t id) {
    auto it = g_maps.find(id);
    return it == g_maps.end() ? nullptr : it->second.get();
}

void lock(int64_t id) {
    MapInfo* m = find(id);
    if (!m || m->locked) return;
    m->locked = true;
    save(*m);
    cout << "[Maps] map " << id << " locked\n";
}

void centreFor(double x, double z, int scale, int32_t& cx, int32_t& cz) {
    const int i = 128 * (1 << scale);
    cx = int32_t(floor((x + 64.0) / i) * i + i / 2 - 64);
    cz = int32_t(floor((z + 64.0) / i) * i + i / 2 - 64);
}

void queueRender(int64_t id) {
    const MapInfo* m = find(id);
    if (!m || (m->locked && m->rendered) || rendering(id)) return;
    auto j = make_unique<Job>();
    j->id = id;
    g_jobs.push_back(std::move(j));
}

bool rendering(int64_t id) {
    for (const auto& j : g_jobs) if (j->id == id) return true;
    return false;
}

vector<Rendered> renderStep(int maxRows, int budgetMs) {
    vector<Rendered> done;
    const auto start = chrono::steady_clock::now();
    for (int rows = 0; rows < maxRows && !g_jobs.empty(); rows++) {
        if (rows && chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start).count() >= budgetMs) break;
        Job& j = *g_jobs.front();
        MapInfo* m = find(j.id);
        if (!m || (m->locked && m->rendered)) { g_jobs.pop_front(); continue; }
        try { renderRow(*m, j); }
        catch (const exception& e) {
            cout << "[Maps] could not render map " << j.id << ": " << e.what() << "\n";
            g_jobs.pop_front();
            continue;
        }
        if (j.row < kSize) continue;
        const bool changed = m->colors != j.colors, first = !m->rendered;
        m->colors = j.colors;
        m->rendered = true;
        if (changed || first) save(*m);
        done.push_back({m->id, changed, first});
        g_jobs.pop_front();
    }
    giveBack();
    return done;
}

}  // namespace maps
