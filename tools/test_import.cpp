// Map import tests. Synthetic maps cover the old formats and negative heights.
// Optional: test_import <map.mcworld|folder> loads a real map, decodes every column and prints a summary.
#include "../LBBNet/Packets/BlockHash.h"
#include "../LBBNet/World/BlockEntities.h"
#include "../LBBNet/World/Dimension.h"
#include "../LBBNet/World/BlockSchema.h"
#include "../LBBNet/World/BlockUpgrade.h"
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/MapReader.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static void le(string& s, uint64_t v, int n) { for (int i = 0; i < n; i++) s += char(v >> (8 * i)); }
static void str(string& s, const string& v) { le(s, v.size(), 2); s += v; }
static void var(string& s, uint64_t v) { while (v >= 128) { s += char(v | 128); v >>= 7; } s += char(v); }

static string key(int x, int z, int tag, int sub = 1000) {
    string k; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); k += char(tag);
    if (sub != 1000) k += char(sub);
    return k;
}
// Palette entry: {name, val} or {name, states{string or int}}
static string entry(const string& name, int val, const map<string, int>& ints = {}, bool states = false) {
    string e = "\x0a"; str(e, "");
    e += '\x08'; str(e, "name"); str(e, name);
    if (states) {
        e += '\x0a'; str(e, "states");
        for (auto& [k, v] : ints) { e += '\x03'; str(e, k); le(e, v, 4); }
        e += '\0';
    } else { e += '\x02'; str(e, "val"); le(e, val, 2); }
    e += '\0';
    return e;
}
// 1-bit storage: blocks listed in `second` use palette entry 1.
static string storage(const string& a, const string& b, const vector<int>& second) {
    vector<uint32_t> words(128, 0);
    for (int i : second) words[i / 32] |= 1u << (i % 32);
    string s = "\x02";
    for (uint32_t w : words) le(s, w, 4);
    le(s, 2, 4);
    return s + a + b;
}
static int at(int x, int y, int z) { return x << 8 | z << 4 | y; }

static void writeWorld(const fs::path& dir, const vector<pair<string, string>>& records, const vector<string>& deleted) {
    fs::create_directories(dir / "db");
    string batch;
    le(batch, 1, 8);
    le(batch, records.size() + deleted.size(), 4);
    for (auto& [k, v] : records) { batch += '\x01'; var(batch, k.size()); batch += k; var(batch, v.size()); batch += v; }
    for (auto& k : deleted) { batch += '\0'; var(batch, k.size()); batch += k; }
    ofstream f(dir / "db" / "000001.log", ios::binary);
    for (size_t p = 0; p < batch.size();) { // split into leveldb log fragments
        const size_t pos = size_t(f.tellp()), left = 32768 - pos % 32768;
        if (left < 7) { f << string(left, '\0'); continue; }
        const size_t n = min(left - 7, batch.size() - p);
        const bool first = p == 0, last = p + n == batch.size();
        string h; le(h, 0, 4); le(h, n, 2); h += char(first && last ? 1 : first ? 2 : last ? 4 : 3);
        f << h << batch.substr(p, n);
        p += n;
    }
}

static string nameAt(int x, int y, int z) { string n; int32_t h; importedBlockAt(x, y, z, n, h); return n; }
static int32_t hashAt(int x, int y, int z) { string n; int32_t h; importedBlockAt(x, y, z, n, h); return h; }

// Old-format signs, heads, banners and chests (classic NBT, written by hand).
static string tag(int type, const string& name, const string& payload) { string s(1, char(type)); str(s, name); return s + payload; }
static string num(int type, const string& name, int64_t v, int n) { string p; le(p, uint64_t(v), n); return tag(type, name, p); }
static string text(const string& name, const string& v) { string p; str(p, v); return tag(8, name, p); }
static string listOf(const string& name, const vector<string>& compounds) {
    string p(1, '\x0a'); le(p, compounds.size(), 4);
    for (auto& c : compounds) p += c + '\0';
    return tag(9, name, p);
}
static string entity(const string& id, int x, int y, int z, const string& rest) {
    return tag(10, "", text("id", id) + num(3, "x", x, 4) + num(3, "y", y, 4) + num(3, "z", z, 4) + rest + '\0');
}

// A map with Nether chunks: its own chunk is used, other Nether chunks are generated, the Overworld is unaffected.
static void netherChunks(const fs::path& dir) {
    auto netherKey = [](int x, int z, int tag, int sub) { string k; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); le(k, 1, 4); k += char(tag); k += char(sub); return k; };
    string over = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:stone", 0), {at(0, 0, 0)});
    string nether = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:soul_sand", 0), {at(1, 0, 1)});
    string below = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:glowstone", 0), {at(2, 0, 2)});
    writeWorld(dir, {{key(0, 0, 0x2F, 0), over}, {netherKey(0, 0, 0x2F, 0), nether}, {netherKey(0, 0, 0x2F, 6), below}}, {});
    loadImportedWorld(dir.string());
    auto inDim = [](int d, int x, int y, int z) { DimensionScope s(d); return nameAt(x, y, z); };
    CHECK(inDim(1, 1, 0, 1) == "minecraft:soul_sand");            // from the map
    CHECK(inDim(1, 2, 96, 2) == "minecraft:glowstone");           // sub-chunk 6 of the same Nether chunk
    CHECK(inDim(1, 3, 1, 3) == "minecraft:air");                  // a map chunk is not topped up with generated terrain
    CHECK(inDim(0, 0, 0, 0) == "minecraft:stone" && inDim(0, 1, 0, 1) == "minecraft:air");
    CHECK(inDim(1, 40, 0, 40) == "minecraft:bedrock");            // no map chunk there: generated
    CHECK(inDim(1, 40, 127, 40) == "minecraft:bedrock");
    CHECK(inDim(1, 1, 128, 1) == "minecraft:air" && inDim(1, 1, -1, 1) == "minecraft:air");
    DimensionScope s(kNether);
    CHECK(importedTopSubChunk(0, 0) == 6 && importedTopSubChunk(5, 5) == 7);
}

// The map's End chunks are used where it has them (sections 0-15), and the rest is generated.
static void endChunks(const fs::path& dir) {
    auto endKey = [](int x, int z, int tag, int sub) { string k; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); le(k, 2, 4); k += char(tag); k += char(sub); return k; };
    string low = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:end_stone", 0), {at(1, 0, 1)});
    string high = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:purpur_block", 0), {at(2, 0, 2)});
    string tooHigh = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:stone", 0), {at(0, 0, 0)});
    string over = "\x08\x01" + storage(entry("minecraft:air", 0), entry("minecraft:stone", 0), {at(0, 0, 0)});
    writeWorld(dir, {{key(0, 0, 0x2F, 0), over}, {endKey(7, 7, 0x2F, 0), low}, {endKey(7, 7, 0x2F, 15), high}, {endKey(7, 7, 0x2F, 16), tooHigh}}, {});
    loadImportedWorld(dir.string());
    auto inDim = [](int d, int x, int y, int z) { DimensionScope s(d); return nameAt(x, y, z); };
    CHECK(inDim(2, 7 * 16 + 1, 0, 7 * 16 + 1) == "minecraft:end_stone");
    CHECK(inDim(2, 7 * 16 + 2, 240, 7 * 16 + 2) == "minecraft:purpur_block");
    CHECK(inDim(2, 7 * 16, 256, 7 * 16) == "minecraft:air");                 // section 16 is outside the End and was dropped
    CHECK(inDim(2, 0, 50, 0) != "minecraft:air");                            // generated main island
    CHECK(inDim(0, 0, 0, 0) == "minecraft:stone" && inDim(1, 7 * 16 + 1, 0, 7 * 16 + 1) != "minecraft:end_stone");
    DimensionScope s(kEnd);
    CHECK(importedTopSubChunk(7, 7) == 15);
}

static void blockEntities(const fs::path& dir) {
    string v2 = "\x08\x01";
    // 2-bit storage: old data-value blocks, one per column x = 0..5
    const pair<const char*, int> old[] = {{"minecraft:air", 0}, {"minecraft:skull", 1}, {"minecraft:chest", 5},
                                          {"minecraft:standing_sign", 4}, {"minecraft:wall_sign", 2},
                                          {"minecraft:standing_banner", 8}, {"minecraft:wall_banner", 3}};
    v2 += char(3 << 1); // 3 bits per block
    vector<uint32_t> words(410, 0);
    const pair<int, int> placed[] = {{0, 1}, {2, 2}, {4, 3}, {5, 4}, {6, 5}, {7, 6}}; // x, palette index
    for (auto [x, id] : placed) words[size_t(at(x, 0, 0) / 10)] |= uint32_t(id) << (at(x, 0, 0) % 10 * 3);
    for (uint32_t w : words) le(v2, w, 4);
    le(v2, 7, 4);
    for (const auto& [name, val] : old) v2 += entry(name, val);
    const string ents =
        entity("Skull", 0, 0, 0, num(1, "SkullType", 3, 1) + num(1, "Rot", 4, 1)) +
        entity("Sign", 1, 0, 0, text("Text", "old\nsign")) +
        entity("Chest", 2, 0, 0, listOf("Items", {
            num(1, "Slot", 0, 1) + text("Name", "minecraft:wool") + num(2, "Damage", 14, 2) + num(1, "Count", 5, 1),
            num(1, "Slot", 1, 1) + text("Name", "minecraft:iron_sword") + num(2, "Damage", 9, 2) + num(1, "Count", 1, 1),
            num(1, "Slot", 2, 1) + text("Name", "mymod:gizmo") + num(1, "Count", 1, 1),
            num(1, "Slot", 26, 1) + num(2, "id", 1, 2) + num(2, "Damage", 0, 2) + num(1, "Count", 64, 1)})) +
        entity("Banner", 3, 0, 0, num(3, "Base", 4, 4) + listOf("Patterns", {num(3, "Color", 1, 4) + text("Pattern", "bri")}));
    writeWorld(dir, {{key(0, 0, 0x2F, 0), v2}, {key(0, 0, 0x31), ents}}, {});
    loadImportedWorld(dir.string());
    CHECK(nameAt(0, 0, 0) == "minecraft:player_head");
    auto isBlock = [](int x, const string& name, const string& key, const Tag& value) {
        BlockDesc d;
        d.name = name;
        d.states[key] = value;
        return nameAt(x, 0, 0) == name && hashAt(x, 0, 0) == blockDescHash(d);
    };
    Tag east; east.type = 8; east.s = "east";
    auto number = [](int v) { Tag t; t.type = 3; t.i = v; return t; };
    CHECK(isBlock(2, "minecraft:chest", "minecraft:cardinal_direction", east));
    CHECK(isBlock(4, "minecraft:standing_sign", "ground_sign_direction", number(4)));
    CHECK(isBlock(5, "minecraft:wall_sign", "facing_direction", number(2)));
    CHECK(isBlock(6, "minecraft:standing_banner", "ground_sign_direction", number(8)));
    CHECK(isBlock(7, "minecraft:wall_banner", "facing_direction", number(3)));

    Tag e;
    CHECK(importedBlockEntity(1, 0, 0, e));
    upgradeBlockEntityForClient(e);
    CHECK(e.get("FrontText") && e.get("BackText") && !e.get("Text"));
    CHECK(e.get("FrontText")->get("Text")->s == "old\nsign");

    CHECK(importedBlockEntity(0, 0, 0, e));
    upgradeBlockEntityForClient(e);
    float degrees = 0;
    if (e.get("Rotation")) memcpy(&degrees, &e.get("Rotation")->i, 4);
    CHECK(degrees == 90.0f);

    CHECK(importedBlockEntity(2, 0, 0, e));
    const auto items = chestItemsFrom(e);
    CHECK(items.size() == 3); // the unknown item is left out
    if (items.size() == 3) {
        CHECK(items[0].name == "minecraft:red_wool" && items[0].count == 5 && items[0].blockRuntimeId != 0);
        CHECK(items[1].name == "minecraft:iron_sword" && items[1].aux == 0 && !items[1].nbt.empty());
        CHECK(items[2].name == "minecraft:stone" && items[2].slot == 26);
    }
    upgradeBlockEntityForClient(e);
    CHECK(!e.get("Items"));

    CHECK(importedBlockEntity(3, 0, 0, e));
    upgradeBlockEntityForClient(e);
    CHECK(e.get("Patterns") && e.get("Patterns")->list.size() == 1);
    vector<uint8_t> all, one, other;
    appendImportedBlockEntities(all, 0, 0, nullptr);
    appendImportedBlockEntities(one, 0, 0, nullptr, 0);
    appendImportedBlockEntities(other, 0, 0, nullptr, 1);
    CHECK(!all.empty() && all == one && other.empty());
}

static void synthetic(const fs::path& dir) {
    // chunk (0,0): version 9 at y=-64 with a water layer; legacy-named `val` blocks
    string v9 = "\x09\x02"; v9 += char(-4);
    v9 += storage(entry("minecraft:air", 0), entry("minecraft:wool", 14), {at(1, 0, 2)});
    v9 += storage(entry("minecraft:air", 0), entry("minecraft:water", 0), {at(1, 0, 2)});
    // version 8 with old-style states
    string v8 = "\x08\x01";
    v8 += storage(entry("minecraft:air", 0), entry("minecraft:oak_stairs", 0, {{"weirdo_direction", 0}, {"upside_down_bit", 0}}, true), {at(5, 0, 5)});
    // version 1
    string v1 = "\x01" + storage(entry("minecraft:air", 0), entry("minecraft:grass", 0), {at(0, 0, 0)});
    // chunk (1,0): version 0 numeric ids: stone_type 1 = granite, two fences side by side, an id nobody knows
    string v0(1 + 4096 + 2048, '\0');
    auto setFlat = [&](int i, int id, int meta) { v0[1 + i] = char(id); v0[4097 + i / 2] |= char(meta << (i % 2 * 4)); };
    setFlat(at(0, 0, 0), 1, 1);
    setFlat(at(2, 1, 2), 85, 1);
    setFlat(at(3, 1, 2), 85, 1);
    setFlat(at(9, 9, 9), 230, 0); // no block ever had this id
    setFlat(at(8, 9, 9), 254, 0);
    // chunk (2,0): current-format states must survive unchanged; old connecting blocks are filled in
    string v2 = "\x08\x01";
    v2 += storage(entry("minecraft:air", 0), entry("minecraft:glass_pane", 0), {at(2, 0, 2), at(3, 0, 2)});
    string bad = "\x08\x01";
    bad += storage(entry("minecraft:air", 0), entry("mymod:thing", 0), {at(0, 0, 0)});
    // chunk (-1,-1): pre-1.0 LegacyTerrain, birch planks at y=70
    string lt(32768 + 16384 + 16384 + 16384 + 256 + 1024, '\0');
    const int li = 0 << 11 | 0 << 7 | 70;
    lt[li] = 5; lt[32768 + li / 2] = 2;

    writeWorld(dir, {{key(0, 0, 0x2F, -4), v9}, {key(0, 0, 0x2F, 0), v8}, {key(0, 0, 0x2F, 1), v1}, {key(1, 0, 0x2F, 0), v0},
                     {key(-1, -1, 0x30), lt}, {key(2, 0, 0x2F, 0), v2}, {key(2, 0, 0x2F, 1), bad}, {key(7, 7, 0x2F, 0), v1}, {"chunk:0:0", "own"}},
               {key(7, 7, 0x2F, 0)});
    CHECK(isVanillaWorldFolder(dir.string()));
    loadImportedWorld(dir.string());
    CHECK(nameAt(1, -64, 2) == "minecraft:red_wool");
    CHECK(nameAt(0, -64, 0) == "minecraft:air");
    CHECK(nameAt(5, 0, 5) == "minecraft:oak_stairs");
    CHECK(hashAt(5, 0, 5) == computeBlockHash("minecraft:oak_stairs", {{"weirdo_direction", BlockStateValue::ofInt(0)},
          {"upside_down_bit", BlockStateValue::ofByte(0)}, {"minecraft:corner", BlockStateValue::ofString("none")}}));
    CHECK(nameAt(0, 16, 0) == "minecraft:grass_block");
    CHECK(nameAt(16, 0, 0) == "minecraft:granite");
    CHECK(nameAt(18, 1, 2) == "minecraft:spruce_fence");
    const auto yes = BlockStateValue::ofByte(1), no = BlockStateValue::ofByte(0);
    CHECK(hashAt(18, 1, 2) == computeBlockHash("minecraft:spruce_fence", {{"minecraft:connection_east", yes},
          {"minecraft:connection_west", no}, {"minecraft:connection_north", no}, {"minecraft:connection_south", no}}));
    CHECK(nameAt(25, 9, 9) == "minecraft:info_update");
    CHECK(nameAt(24, 9, 9) == "minecraft:hard_white_stained_glass");
    CHECK(nameAt(32, 16, 0) == "minecraft:info_update"); // custom block: logged, not a crash
    CHECK(hashAt(34, 0, 2) == computeBlockHash("minecraft:glass_pane", {{"minecraft:connection_east", yes},
          {"minecraft:connection_west", no}, {"minecraft:connection_north", no}, {"minecraft:connection_south", no}}));
    CHECK(nameAt(-16, 70, -16) == "minecraft:birch_planks");
    CHECK(importedTopSubChunk(7, 7) == -5); // deleted record stays deleted
    CHECK(importedTopSubChunk(0, 0) == 1);
    vector<uint8_t> out;
    appendImportedSubChunk(out, 0, 0, -4, nullptr);
    CHECK(out.size() > 3 && out[0] == 9 && out[1] == 2 && int8_t(out[2]) == -4);
}

static Tag str8(const string& v) { Tag t; t.type = 8; t.s = v; return t; }
static Tag num(uint8_t type, int v) { Tag t; t.type = type; t.i = v; return t; }

// Every block state the client knows, saved by the current version, must come through unchanged.
static void everyState() {
    size_t checked = 0, changed = 0;
    for (size_t r = 0; r < kBlockSchemaRowCount; r++) {
        const string row = kBlockSchemaRows[r];
        const size_t bar = row.find('|');
        vector<map<string, Tag>> states{{}};
        for (size_t p = bar + 1; p < row.size();) {
            const size_t end = min(row.find(';', p), row.size()), eq = row.find('=', p);
            const string key = row.substr(p, eq - p);
            vector<map<string, Tag>> next;
            for (size_t v = eq + 1; v < end;) {
                const size_t c = min(row.find(',', v), end);
                const char type = row[v];
                const string text = row.substr(v + 1, c - v - 1);
                for (auto s : states) {
                    s[key] = type == 's' ? str8(text) : num(type == 'b' ? 1 : 3, stoi(text));
                    next.push_back(s);
                }
                v = c + 1;
            }
            states = next;
            p = end + 1;
        }
        for (const auto& s : states) {
            Tag e; e.type = 10;
            e.fields["name"] = str8(row.substr(0, bar));
            e.fields["states"].type = 10;
            e.fields["states"].fields = s;
            BlockDesc want; want.name = row.substr(0, bar); want.states = s;
            const BlockDesc got = upgradePaletteEntry(e); // no version: valid states are left alone
            checked++;
            if (!got.known || blockDescHash(got) != blockDescHash(want)) changed++;
        }
    }
    printf("%zu client block states checked, %zu changed\n", checked, changed);
    CHECK(checked > 20000 && changed == 0);
}

int main(int argc, char** argv) {
    everyState();
    const fs::path tmp = fs::temp_directory_path() / "lbcore_import_test";
    fs::remove_all(tmp);
    synthetic(tmp);
    const fs::path tmp2 = fs::path(tmp) += "_entities";
    fs::remove_all(tmp2);
    blockEntities(tmp2);
    { const fs::path tmp4 = fs::path(tmp) += "_end"; fs::remove_all(tmp4); endChunks(tmp4); fs::remove_all(tmp4); }
    { const fs::path tmp3 = fs::path(tmp) += "_nether"; fs::remove_all(tmp3); netherChunks(tmp3); fs::remove_all(tmp3); }
    fs::remove_all(tmp2);
    fs::remove_all(tmp);

    if (argc > 1) {
        const auto before = fs::is_regular_file(argv[1]) ? fs::last_write_time(argv[1]) : fs::file_time_type();
        loadImportedWorld(argv[1]);
        vector<string> warnings;
        const auto records = readChunkRecords(readMapFiles(argv[1]), warnings);
        map<pair<int32_t, int32_t>, bool> columns;
        for (auto& [k, v] : records) {
            if (k.size() > 10) continue;
            int32_t x, z; memcpy(&x, k.data(), 4); memcpy(&z, k.data() + 4, 4);
            columns[{x, z}] = true;
        }
        map<string, int> blocks;
        size_t bytes = 0;
        for (auto& [c, unused] : columns) {
            const int top = importedTopSubChunk(c.first, c.second);
            for (int sy = -4; sy <= top; sy++) {
                vector<uint8_t> out;
                appendImportedSubChunk(out, c.first, c.second, sy, nullptr);
                bytes += out.size();
                for (int i = 0; i < 4096; i++) {
                    const string n = nameAt(c.first * 16 + (i >> 8), sy * 16 + (i & 15), c.second * 16 + (i >> 4 & 15));
                    if (n != "minecraft:air") blocks[n]++;
                }
            }
            vector<uint8_t> entities;
            appendImportedBlockEntities(entities, c.first, c.second, nullptr);
            bytes += entities.size();
        }
        int total = 0;
        for (auto& [n, c] : blocks) total += c;
        int32_t x, y, z; importedSpawn(x, y, z);
        printf("%zu block types, %d non-air blocks, %zu network bytes, spawn %d %d %d, standing on %s\n", blocks.size(), total, bytes,
               x, y, z, nameAt(x, y - 1, z).c_str());
        CHECK(before == (fs::is_regular_file(argv[1]) ? fs::last_write_time(argv[1]) : fs::file_time_type()));
    }
    printf(failures ? "%d FAILURES\n" : "import tests passed\n", failures);
    return failures != 0;
}
