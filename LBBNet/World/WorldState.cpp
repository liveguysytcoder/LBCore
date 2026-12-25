#include "Dimension.h"
#include "WorldState.h"
#include "BlockEntities.h"
#include "MapReader.h"
#include "../Server/FileUtil.h"
#include <climits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>

using namespace std;
namespace fs = std::filesystem;

namespace {

string g_stateDir;
using Pos = tuple<int, int32_t, int32_t, int32_t>;   // dimension, x, z, y
map<Pos, Tag> g_blockData;
constexpr int kMaxDimension = 15;

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }

bool readAll(const string& path, string& out) {
    ifstream f(path, ios::binary);
    if (!f) return false;
    out.assign(istreambuf_iterator<char>(f), istreambuf_iterator<char>());
    return true;
}

// Size and time of the map's files, to notice that the original was replaced.
string fingerprint(const string& source) {
    error_code ec;
    string out;
    auto one = [&](const fs::path& p, const string& name) {
        const auto size = fs::file_size(p, ec);
        if (ec) return;
        const auto time = fs::last_write_time(p, ec);
        if (ec) return;
        out += name + " " + to_string(size) + " " + to_string(static_cast<long long>(time.time_since_epoch().count())) + "\n";
    };
    if (fs::is_directory(source, ec)) {
        one(fs::path(source) / "db" / "CURRENT", "CURRENT");
        one(fs::path(source) / "level.dat", "level.dat");
    } else {
        one(source, "map");
    }
    return out;
}

string copyPath(const string& stateDir, bool folder) { return stateDir + (folder ? "/base_map" : "/base_map.mcworld"); }

string existingCopy(const string& stateDir) {
    error_code ec;
    for (bool folder : {false, true})
        if (fs::exists(copyPath(stateDir, folder), ec)) return copyPath(stateDir, folder);
    return "";
}

// Copies the map to `dest` through a temporary name, after checking that the copy can be read.
bool copyMap(const string& source, const string& dest) {
    error_code ec;
    const string tmp = dest + ".tmp";
    fs::remove_all(tmp, ec);
    try {
        if (fs::is_directory(source)) {
            fs::create_directories(fs::path(tmp) / "db");
            if (fs::exists(fs::path(source) / "level.dat")) fs::copy_file(fs::path(source) / "level.dat", fs::path(tmp) / "level.dat");
            for (const auto& e : fs::directory_iterator(fs::path(source) / "db"))
                if (e.is_regular_file() && e.path().filename() != "LOCK") fs::copy_file(e.path(), fs::path(tmp) / "db" / e.path().filename());
        } else {
            fs::copy_file(source, tmp);
        }
        vector<string> warnings;
        if (readChunkRecords(readMapFiles(tmp), warnings).empty()) throw runtime_error("the copy holds no chunks");
        fs::remove_all(dest, ec);
        fs::rename(tmp, dest);
        return true;
    } catch (const exception& e) {
        cout << "[World] WARNING: could not copy " << source << ": " << e.what() << "\n";
        fs::remove_all(tmp, ec);
        return false;
    }
}

void saveBlockData(int dimension) {
    if (g_stateDir.empty()) return;
    Tag root, list;
    root.type = 10;
    list.type = 9;
    list.elemType = 10;
    for (const auto& [pos, tag] : g_blockData)
        if (get<0>(pos) == dimension) list.list.push_back(tag);
    root.fields["BlockEntities"] = std::move(list);
    const string dir = dimensionDir(g_stateDir, dimension);
    if (!makeDirs(dir) || !writeNbtFile(dir + "/block_data.nbt", root)) cout << "[World] WARNING: could not save block data in " << dir << "\n";
}

bool positionOf(const Tag& t, int32_t& x, int32_t& y, int32_t& z) {
    const Tag *a = t.get("x"), *b = t.get("y"), *c = t.get("z");
    if (!a || !b || !c) return false;
    x = int32_t(a->i); y = int32_t(b->i); z = int32_t(c->i);
    return true;
}

} // namespace

string dimensionDir(const string& stateDir, int dimension) {
    return dimension == 0 ? stateDir : stateDir + "/dimension_" + to_string(dimension);
}

bool writeNbtFile(const string& path, const Tag& root) {
    const string tmp = path + ".tmp", bytes = classicNbt(root);
    {
        ofstream f(tmp, ios::binary | ios::trunc);
        f.write(bytes.data(), streamsize(bytes.size()));
        f.flush();
        if (!f) { removeFile(tmp); return false; }
    }
    if (!replaceFile(tmp, path)) { removeFile(tmp); return false; }
    return true;
}

bool readNbtFile(const string& path, Tag& out) {
    string bytes;
    if (!readAll(path, bytes)) return false;
    size_t o = 0;
    if (readNbt(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), o, out) && out.type == 10) return true;
    cout << "[World] WARNING: " << path << " is damaged; kept as " << path << ".damaged\n";
    replaceFile(path, path + ".damaged");
    return false;
}

string prepareWorkingMap(const string& source, const string& stateDir) {
    string copy = existingCopy(stateDir);
    const string info = stateDir + "/base_map.info";
    if (!copy.empty()) {
        string saved;
        const string now = fingerprint(source);
        if (readAll(info, saved) && !now.empty() && saved != now)
            cout << "[World] NOTE: " << source << " has changed since it was copied. Still serving the working copy; "
                    "use /resetworld confirm to start over from the new map.\n";
        return copy;
    }
    error_code ec;
    copy = copyPath(stateDir, fs::is_directory(source, ec));
    if (!makeDirs(stateDir) || !copyMap(source, copy)) return source;
    ofstream(info, ios::binary) << fingerprint(source);
    cout << "[World] Made a working copy of " << source << " at " << copy << "\n";
    return copy;
}

bool scheduleWorldReset() {
    if (g_stateDir.empty()) return false;
    ofstream f(g_stateDir + "/reset.pending");
    f << "reset\n";
    f.flush();
    return bool(f);
}

bool applyPendingReset(const string& stateDir, const string& source) {
    error_code ec;
    const string marker = stateDir + "/reset.pending", backup = stateDir + "/backup_before_reset";
    if (!fs::exists(marker, ec)) return false;

    // Get the fresh copy first: if that fails, nothing is touched.
    string dest, fresh;
    if (!source.empty()) {
        dest = copyPath(stateDir, fs::is_directory(source, ec));
        fresh = dest + ".new";
        if (!copyMap(source, fresh)) {
            cout << "[World] ERROR: reset postponed, the original map cannot be read. Nothing was changed.\n";
            return false;
        }
    }
    fs::remove_all(backup, ec);
    fs::create_directories(backup, ec);
    bool ok = true;
    auto stash = [&](const string& name) {
        if (!fs::exists(stateDir + "/" + name, ec)) return;
        fs::rename(stateDir + "/" + name, backup + "/" + name, ec);
        if (ec) { cout << "[World] ERROR: reset could not move " << name << ": " << ec.message() << "\n"; ok = false; }
    };
    for (const char* name : {"block_edits.bin", "block_data.nbt", "entities.nbt", "mobs.nbt", "liquid_layer1.bin", "liquid_ticks.nbt", "button_ticks.nbt", "maps"}) stash(name);
    // Players keep their map items across a reset, so the id counter is carried over: ids are never reused.
    if (fs::exists(backup + "/maps/next_id.txt", ec)) {
        fs::create_directories(stateDir + "/maps", ec);
        fs::copy_file(backup + "/maps/next_id.txt", stateDir + "/maps/next_id.txt", fs::copy_options::overwrite_existing, ec);
        if (ec) cout << "[World] WARNING: could not keep the map id counter: " << ec.message() << "\n";
    }
    for (int d = 1; d <= kMaxDimension; d++) stash("dimension_" + to_string(d));
    if (source.empty()) stash("db");                        // LBCore's own world: its chunk cache
    else { stash("base_map"); stash("base_map.mcworld"); }
    if (ok && !source.empty()) {
        fs::rename(fresh, dest, ec);
        ok = !ec;
        if (ok) ofstream(stateDir + "/base_map.info", ios::binary) << fingerprint(source);
    }
    if (!ok) {
        cout << "[World] ERROR: the reset is incomplete and will be tried again at the next start\n";
        return false;
    }
    fs::remove(marker, ec);
    cout << "[World] World reset. The previous state is in " << backup << "\n";
    return true;
}

void loadBlockData(const string& stateDir) {
    g_stateDir = stateDir;
    g_blockData.clear();
    for (int d = 0; d <= kMaxDimension; d++) {
        Tag root;
        if (!readNbtFile(dimensionDir(stateDir, d) + "/block_data.nbt", root)) continue;
        const Tag* list = root.get("BlockEntities");
        if (!list || list->type != 9) continue;
        for (const Tag& t : list->list) {
            int32_t x, y, z;
            if (t.type == 10 && positionOf(t, x, y, z)) g_blockData[{d, x, z, y}] = t;
            else cout << "[World] a saved block entity without a position was skipped\n";
        }
    }
    if (!g_blockData.empty()) cout << "[World] Loaded " << g_blockData.size() << " saved block entities\n";
}

void setBlockData(int dimension, const Tag& entity) {
    int32_t x, y, z;
    if (!positionOf(entity, x, y, z)) return;
    g_blockData[{dimension, x, z, y}] = entity;
    saveBlockData(dimension);
}

static bool g_dirtyDimension[kDimensionCount] = {};

void setBlockDataDeferred(int dimension, const Tag& entity) {
    int32_t x, y, z;
    if (!positionOf(entity, x, y, z) || dimension < 0 || dimension >= kDimensionCount) return;
    g_blockData[{dimension, x, z, y}] = entity;
    g_dirtyDimension[dimension] = true;
}

void flushBlockData() {
    for (int d = 0; d < kDimensionCount; d++)
        if (g_dirtyDimension[d]) { g_dirtyDimension[d] = false; saveBlockData(d); }
}

void removeBlockData(int dimension, int32_t x, int32_t y, int32_t z) {
    if (g_blockData.erase({dimension, x, z, y})) saveBlockData(dimension);
}

const Tag* blockDataAt(int dimension, int32_t x, int32_t y, int32_t z) {
    auto it = g_blockData.find({dimension, x, z, y});
    return it == g_blockData.end() ? nullptr : &it->second;
}

void appendBlockData(vector<uint8_t>& out, int dimension, int32_t cx, int32_t cz, int onlySubChunk) {
    for (int x = cx * 16; x < cx * 16 + 16; x++) {
        for (auto it = g_blockData.lower_bound({dimension, x, cz * 16, INT32_MIN});
             it != g_blockData.end() && get<0>(it->first) == dimension && get<1>(it->first) == x && get<2>(it->first) < cz * 16 + 16; ++it) {
            if (onlySubChunk != 1000 && (get<3>(it->first) >> 4) != onlySubChunk) continue;
            Tag t = it->second;
            upgradeBlockEntityForClient(t);
            writeNetworkNbt(out, t);
        }
    }
}

bool placedBlockData(const string& name, int32_t x, int32_t y, int32_t z, float yaw, Tag& out) {
    out = Tag();
    out.type = 10;
    Tag id;
    id.type = 8;
    if (name == "minecraft:chest" || name == "minecraft:trapped_chest") {
        id.s = "Chest";
        Tag items;
        items.type = 9;
        items.elemType = 10;
        out.fields["Items"] = items;
    } else {
        int type = -1;
        for (int i = 0; i < 7; i++)
            if (name == skullBlockName(i)) type = i;
        if (type < 0) return false;
        id.s = "Skull";
        out.fields["SkullType"] = num(1, type);
        const float degrees = float(int(std::floor(yaw * 16.0f / 360.0f + 0.5f)) & 15) * 22.5f;
        uint32_t bits;
        memcpy(&bits, &degrees, 4);
        out.fields["Rotation"] = num(5, bits);
    }
    out.fields["id"] = id;
    out.fields["x"] = num(3, x);
    out.fields["y"] = num(3, y);
    out.fields["z"] = num(3, z);
    return true;
}
