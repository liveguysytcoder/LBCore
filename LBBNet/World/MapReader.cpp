#include "MapReader.h"
#include <zlib.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>

using namespace std;
namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxFile = size_t(1) << 30; // refuse absurd sizes from a damaged archive

[[noreturn]] void fail(const string& why) { throw runtime_error(why); }

Bytes readWhole(const fs::path& p) {
    ifstream f(p, ios::binary | ios::ate);
    if (!f) fail("cannot read " + p.string());
    const auto n = f.tellg();
    if (n < 0 || size_t(n) > kMaxFile) fail("file too large: " + p.string());
    Bytes b(static_cast<size_t>(n));
    f.seekg(0);
    if (n > 0 && !f.read(reinterpret_cast<char*>(b.data()), n)) fail("short read: " + p.string());
    return b;
}

// windowBits: -15 = raw deflate, 15 = zlib wrapper.
bool inflateAll(const uint8_t* in, size_t n, int windowBits, string& out) {
    z_stream z{};
    if (inflateInit2(&z, windowBits) != Z_OK) return false;
    z.next_in = const_cast<Bytef*>(in);
    z.avail_in = static_cast<uInt>(n);
    char buf[1 << 15];
    int rc = Z_OK;
    out.clear();
    while (rc == Z_OK) {
        z.next_out = reinterpret_cast<Bytef*>(buf);
        z.avail_out = sizeof(buf);
        rc = inflate(&z, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) break;
        out.append(buf, sizeof(buf) - z.avail_out);
        if (out.size() > kMaxFile) break;
    }
    inflateEnd(&z);
    return rc == Z_STREAM_END;
}

uint64_t le(const uint8_t* p, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= uint64_t(p[i]) << (8 * i);
    return v;
}

// ---------------------------------------------------------------- zip
MapFiles readZip(const Bytes& z) {
    auto need = [&](uint64_t off, uint64_t n) { if (off > z.size() || n > z.size() - off) fail("damaged zip"); };
    if (z.size() < 22) fail("not a zip file");
    size_t eocd = z.size() - 22;
    while (le(&z[eocd], 4) != 0x06054b50) {
        if (eocd == 0 || z.size() - eocd > 70000) fail("not a zip file (no end record)");
        eocd--;
    }
    uint64_t count = le(&z[eocd + 10], 2), off = le(&z[eocd + 16], 4);
    if ((count == 0xFFFF || off == 0xFFFFFFFF) && eocd >= 20 && le(&z[eocd - 20], 4) == 0x07064b50) {
        const uint64_t e64 = le(&z[eocd - 12], 8);
        need(e64, 56);
        count = le(&z[e64 + 32], 8);
        off = le(&z[e64 + 48], 8);
    }
    struct Entry { string name; int method; uint64_t csize, usize, local; };
    vector<Entry> entries;
    for (uint64_t i = 0; i < count; i++) {
        need(off, 46);
        const uint8_t* h = &z[off];
        if (le(h, 4) != 0x02014b50) fail("damaged zip directory");
        const size_t nl = le(h + 28, 2), xl = le(h + 30, 2), cl = le(h + 32, 2);
        need(off + 46, nl + xl);
        Entry e{string(reinterpret_cast<const char*>(h + 46), nl), int(le(h + 10, 2)),
                le(h + 20, 4), le(h + 24, 4), le(h + 42, 4)};
        replace(e.name.begin(), e.name.end(), '\\', '/');
        for (size_t x = 46 + nl; x + 4 <= 46 + nl + xl;) { // zip64 extra field
            const size_t id = le(h + x, 2), len = le(h + x + 2, 2);
            size_t q = x + 4;
            if (id == 1) {
                for (uint64_t* f : {&e.usize, &e.csize, &e.local})
                    if (*f == 0xFFFFFFFF && q + 8 <= x + 4 + len && q + 8 <= 46 + nl + xl) { *f = le(h + q, 8); q += 8; }
            }
            x += 4 + len;
        }
        entries.push_back(e);
        off += 46 + nl + xl + cl;
    }
    // The world may sit at the top of the archive or one or more folders down.
    string root;
    bool found = false;
    for (const auto& e : entries) {
        const size_t n = e.name.size();
        if (n >= 10 && e.name.compare(n - 10, 10, "db/CURRENT") == 0 && (n == 10 || e.name[n - 11] == '/')) {
            if (!found || n - 10 < root.size()) root = e.name.substr(0, n - 10);
            found = true;
        }
    }
    if (!found) fail("no db/CURRENT inside the archive (not a Bedrock world)");

    MapFiles out;
    for (const auto& e : entries) {
        if (e.name.compare(0, root.size(), root) != 0) continue;
        const string rel = e.name.substr(root.size());
        const bool isDat = rel == "level.dat";
        const bool isDb = rel.size() > 3 && rel.compare(0, 3, "db/") == 0 && rel.find('/', 3) == string::npos;
        if (!isDat && !isDb) continue;
        if (e.csize > kMaxFile || e.usize > kMaxFile) fail("archive entry too large: " + rel);
        need(e.local, 30);
        const uint64_t data = e.local + 30 + le(&z[e.local + 26], 2) + le(&z[e.local + 28], 2);
        need(data, e.csize);
        Bytes content;
        if (e.method == 0) {
            content.assign(z.begin() + data, z.begin() + data + e.csize);
        } else if (e.method == 8) {
            string s;
            if (!inflateAll(z.data() + data, e.csize, -15, s)) fail("cannot decompress " + rel);
            content.assign(s.begin(), s.end());
        } else {
            fail("unsupported zip compression in " + rel);
        }
        if (isDat) out.levelDat = std::move(content);
        else out.db[rel.substr(3)] = std::move(content);
    }
    return out;
}

// ---------------------------------------------------------------- leveldb
struct Cursor {
    const uint8_t* p;
    const uint8_t* end;
    uint64_t var() {
        uint64_t v = 0;
        for (int s = 0; s < 64; s += 7) {
            if (p >= end) fail("truncated varint");
            const uint8_t b = *p++;
            v |= uint64_t(b & 0x7F) << s;
            if (!(b & 0x80)) return v;
        }
        fail("bad varint");
    }
    string take(uint64_t n) {
        if (n > uint64_t(end - p)) fail("truncated record");
        string s(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
        p += n;
        return s;
    }
    uint64_t fixed(int n) {
        if (end - p < n) fail("truncated record");
        const uint64_t v = le(p, n);
        p += n;
        return v;
    }
};

struct Latest { uint64_t seq; bool deleted; string value; };
using Table = map<string, Latest>;

// Entity storage of 1.18.30+: "digp" + x + z [+ dimension] lists the actors of a chunk, and
// "actorprefix" + 8 byte id holds each actor's NBT.
bool isActorKey(const string& k) {
    if (k.compare(0, 4, "digp") == 0) return k.size() == 12 || k.size() == 16;
    if (k.compare(0, 11, "actorprefix") == 0) return k.size() == 19;
    return false;
}

void put(Table& t, const string& key, uint64_t seq, bool deleted, string value) {
    if (!isChunkKey(key) && !isActorKey(key)) return;
    auto it = t.find(key);
    if (it != t.end() && it->second.seq > seq) return;
    t[key] = Latest{seq, deleted, std::move(value)};
}

string readBlock(const Bytes& f, uint64_t off, uint64_t size) {
    if (off > f.size() || size + 5 > f.size() - off) fail("block outside table");
    const uint8_t* data = f.data() + off;
    const uint8_t type = data[size];
    string out;
    if (type == 0) out.assign(reinterpret_cast<const char*>(data), size);
    else if (type == 4) { if (!inflateAll(data, size, -15, out)) fail("bad raw-zlib block"); }
    else if (type == 2) { if (!inflateAll(data, size, 15, out)) fail("bad zlib block"); }
    else fail("unsupported block compression " + to_string(type));
    return out;
}

template <class F> void forEachEntry(const string& block, F&& fn) {
    if (block.size() < 4) fail("short block");
    const uint8_t* b = reinterpret_cast<const uint8_t*>(block.data());
    const uint64_t restarts = le(b + block.size() - 4, 4);
    if (restarts > (block.size() - 4) / 4) fail("bad restart array");
    Cursor c{b, b + block.size() - 4 - 4 * restarts};
    string key;
    while (c.p < c.end) {
        const uint64_t shared = c.var(), unshared = c.var(), vlen = c.var();
        if (shared > key.size()) fail("bad shared prefix");
        key.resize(static_cast<size_t>(shared));
        key += c.take(unshared);
        fn(key, c.take(vlen));
    }
}

void readTable(const Bytes& f, Table& t) {
    if (f.size() < 48) fail("table too small");
    Cursor c{f.data() + f.size() - 48, f.data() + f.size() - 8};
    c.var(); c.var(); // metaindex handle
    const uint64_t iOff = c.var(), iSize = c.var();
    forEachEntry(readBlock(f, iOff, iSize), [&](const string&, const string& handle) {
        const uint8_t* h = reinterpret_cast<const uint8_t*>(handle.data());
        Cursor hc{h, h + handle.size()};
        const uint64_t off = hc.var(), size = hc.var();
        forEachEntry(readBlock(f, off, size), [&](const string& ikey, const string& value) {
            if (ikey.size() < 8) return;
            const uint64_t tag = le(reinterpret_cast<const uint8_t*>(ikey.data()) + ikey.size() - 8, 8);
            put(t, ikey.substr(0, ikey.size() - 8), tag >> 8, (tag & 0xFF) == 0, value);
        });
    });
}

// Records of a leveldb log/manifest file. A half-written tail is simply where reading stops.
template <class F> void forEachLogRecord(const Bytes& f, F&& fn) {
    string acc;
    bool inRecord = false;
    size_t p = 0;
    while (p + 7 <= f.size()) {
        const size_t left = 32768 - p % 32768;
        if (left < 7) { p += left; continue; }
        const size_t len = le(&f[p + 4], 2);
        const uint8_t type = f[p + 6];
        p += 7;
        if (len > f.size() - p) break;
        const char* d = reinterpret_cast<const char*>(f.data()) + p;
        p += len;
        if (type == 1) { fn(string(d, len)); inRecord = false; }
        else if (type == 2) { acc.assign(d, len); inRecord = true; }
        else if (type == 3 && inRecord) acc.append(d, len);
        else if (type == 4 && inRecord) { acc.append(d, len); fn(acc); inRecord = false; }
    }
}

struct Manifest { set<uint64_t> tables; uint64_t logNumber = 0, prevLog = 0; };

bool readManifest(const MapFiles& files, Manifest& m) {
    auto cur = files.db.find("CURRENT");
    if (cur == files.db.end()) return false;
    string name(cur->second.begin(), cur->second.end());
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
    auto it = files.db.find(name);
    if (it == files.db.end()) return false;
    set<uint64_t> added, removed;
    forEachLogRecord(it->second, [&](const string& rec) {
        const uint8_t* d = reinterpret_cast<const uint8_t*>(rec.data());
        Cursor c{d, d + rec.size()};
        while (c.p < c.end) {
            switch (c.var()) {
                case 1: c.take(c.var()); break;
                case 2: m.logNumber = c.var(); break;
                case 3: case 4: c.var(); break;
                case 5: c.var(); c.take(c.var()); break;
                case 6: { c.var(); removed.insert(c.var()); break; }
                case 7: { c.var(); added.insert(c.var()); c.var(); c.take(c.var()); c.take(c.var()); break; }
                case 9: m.prevLog = c.var(); break;
                default: fail("unknown manifest tag");
            }
        }
    });
    for (uint64_t n : added) if (!removed.count(n)) m.tables.insert(n);
    return true;
}

} // namespace

MapFiles readMapFiles(const string& path) {
    error_code ec;
    if (fs::is_directory(path, ec)) {
        MapFiles out;
        const fs::path dir(path);
        if (fs::exists(dir / "level.dat", ec)) out.levelDat = readWhole(dir / "level.dat");
        if (!fs::is_directory(dir / "db", ec)) fail(path + " has no db/ folder");
        for (const auto& e : fs::directory_iterator(dir / "db")) {
            const string n = e.path().filename().string();
            if (e.is_regular_file() && n != "LOCK" && n.compare(0, 3, "LOG") != 0) out.db[n] = readWhole(e.path());
        }
        return out;
    }
    if (!fs::is_regular_file(path, ec)) fail("map not found: " + path);
    return readZip(readWhole(path));
}

bool isChunkKey(const string& k) {
    const size_t n = k.size();
    if (n != 9 && n != 10 && n != 13 && n != 14) return false;
    for (const char* prefix : {"chunk:", "map_", "digp", "actorprefix", "player", "~", "VILLAGE_"})
        if (k.compare(0, strlen(prefix), prefix) == 0) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(k.data());
    if (n >= 13) { const uint64_t dim = le(p + 8, 4); if (dim != 1 && dim != 2) return false; }
    const uint8_t tag = p[n >= 13 ? 12 : 8];
    const bool sub = (n == 10 || n == 14);
    if (sub) return tag == 0x2F;
    return (tag >= 0x2B && tag <= 0x41 && tag != 0x2F) || tag == 0x76 || tag == 0x77;
}

void readMapRecords(const MapFiles& files, vector<string>& warnings, map<string, string>& chunks, map<string, string>& actors) {
    Manifest m;
    bool haveManifest = false;
    try { haveManifest = readManifest(files, m); }
    catch (const exception& e) { warnings.push_back(string("manifest unreadable: ") + e.what()); }
    if (!haveManifest) warnings.push_back("no usable manifest; reading every table and log");

    Table t;
    for (const auto& [name, data] : files.db) {
        const size_t dot = name.rfind('.');
        if (dot == string::npos) continue;
        const string ext = name.substr(dot + 1);
        if (ext != "ldb" && ext != "sst" && ext != "log") continue;
        const uint64_t num = strtoull(name.c_str(), nullptr, 10);
        try {
            if (ext != "log") {
                if (!haveManifest || m.tables.count(num)) readTable(data, t);
            } else if (!haveManifest || num >= m.logNumber || num == m.prevLog) {
                forEachLogRecord(data, [&](const string& rec) {
                    const uint8_t* d = reinterpret_cast<const uint8_t*>(rec.data());
                    Cursor c{d, d + rec.size()};
                    uint64_t seq = c.fixed(8);
                    const uint64_t cnt = c.fixed(4);
                    for (uint64_t i = 0; i < cnt; i++) {
                        const uint64_t type = c.fixed(1);
                        const string key = c.take(c.var());
                        if (type == 1) put(t, key, seq + i, false, c.take(c.var()));
                        else put(t, key, seq + i, true, "");
                    }
                });
            }
        } catch (const exception& e) {
            warnings.push_back(name + " is damaged (" + e.what() + "); part of the map may be missing");
        }
    }
    chunks.clear();
    actors.clear();
    for (auto& [k, v] : t) {
        if (v.deleted) continue;
        (isActorKey(k) ? actors : chunks).emplace(k, std::move(v.value));
    }
}

map<string, string> readChunkRecords(const MapFiles& files, vector<string>& warnings) {
    map<string, string> chunks, actors;
    readMapRecords(files, warnings, chunks, actors);
    return chunks;
}
