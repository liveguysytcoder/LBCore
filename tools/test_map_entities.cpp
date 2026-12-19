// Armor stands, paintings and item frames of an imported map: synthetic maps in both entity storage
// formats (1.18.30+ digp/actorprefix and the older per-chunk list), bad data, and the exact packet bytes.
// Optional: test_map_entities <map.mcworld|folder> loads a real map and prints what it found.
#include "../LBBNet/World/BlockEntities.h"
#include "../LBBNet/World/ImportedWorld.h"
#include "../LBBNet/World/MapEntities.h"
#include "../LBBNet/World/MapReader.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

// ---- LevelDB log + NBT writers (same approach as test_import) ----
static void le(string& s, uint64_t v, int n) { for (int i = 0; i < n; i++) s += char(v >> (8 * i)); }
static void str(string& s, const string& v) { le(s, v.size(), 2); s += v; }
static void var(string& s, uint64_t v) { while (v >= 128) { s += char(v | 128); v >>= 7; } s += char(v); }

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
static string tag(int type, const string& name, const string& payload) { string s(1, char(type)); str(s, name); return s + payload; }
static string num(int type, const string& name, int64_t v, int n) { string p; le(p, uint64_t(v), n); return tag(type, name, p); }
static string text(const string& name, const string& v) { string p; str(p, v); return tag(8, name, p); }
static string f32(float v) { uint32_t b; memcpy(&b, &v, 4); string s; le(s, b, 4); return s; }
static string f64(double v) { uint64_t b; memcpy(&b, &v, 8); string s; le(s, b, 8); return s; }
static string floats(const string& name, initializer_list<float> v) {
    string p(1, '\x05'); le(p, v.size(), 4);
    for (float f : v) p += f32(f);
    return tag(9, name, p);
}
static string doubles(const string& name, initializer_list<double> v) {
    string p(1, '\x06'); le(p, v.size(), 4);
    for (double f : v) p += f64(f);
    return tag(9, name, p);
}
static string compounds(const string& name, const vector<string>& items) {
    string p(1, '\x0a'); le(p, items.size(), 4);
    for (auto& c : items) p += c + '\0';
    return tag(9, name, p);
}
static string compound(const string& name, const string& body) { return tag(10, name, body + '\0'); }
static string root(const string& body) { return tag(10, "", body + '\0'); }

static string item(const string& name, int count = 1, int damage = 0) {
    return num(1, "Count", count, 1) + num(2, "Damage", damage, 2) + text("Name", name) + num(1, "WasPickedUp", 0, 1);
}
static string emptyItem() { return num(1, "Count", 0, 1) + num(2, "Damage", 0, 2) + text("Name", ""); }

static string actorId(uint64_t hi, uint32_t lo) { string s; for (int i = 3; i >= 0; i--) s += char(hi >> (8 * i)); for (int i = 3; i >= 0; i--) s += char(lo >> (8 * i)); return s; }
static string digpKey(int x, int z) { string k = "digp"; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); return k; }
static string chunkKey(int x, int z, int t) { string k; le(k, uint32_t(x), 4); le(k, uint32_t(z), 4); k += char(t); return k; }

// ---- packet reader ----
struct Rd {
    const vector<uint8_t>& b; size_t o = 0; bool bad = false;
    uint64_t var() { uint64_t v = 0; for (int s = 0; s < 70; s += 7) { if (o >= b.size()) { bad = true; return 0; } uint8_t c = b[o++]; v |= uint64_t(c & 127) << s; if (!(c & 128)) return v; } bad = true; return 0; }
    int64_t zz() { uint64_t v = var(); return int64_t(v >> 1) ^ -int64_t(v & 1); }
    float f() { if (o + 4 > b.size()) { bad = true; return 0; } float x; memcpy(&x, &b[o], 4); o += 4; return x; }
    uint8_t u8() { if (o >= b.size()) { bad = true; return 0; } return b[o++]; }
    string s() { size_t n = size_t(var()); if (o + n > b.size()) { bad = true; return ""; } string r(reinterpret_cast<const char*>(&b[o]), n); o += n; return r; }
    bool end() const { return !bad && o == b.size(); }
};

static bool contains(const vector<uint8_t>& b, const string& needle) {
    return string(b.begin(), b.end()).find(needle) != string::npos;
}

static void world(const fs::path& dir, vector<pair<string, string>> extra) {
    // A block entity record makes chunk 0,0 exist; it holds three item frames.
    string frames;
    frames += root(text("id", "ItemFrame") + num(3, "x", 1, 4) + num(3, "y", 64, 4) + num(3, "z", 1, 4) +
                   num(1, "ItemRotation", 2, 1) + compound("Item", num(2, "id", 35, 2) + num(2, "Damage", 14, 2) + num(1, "Count", 1, 1)));
    frames += root(text("id", "ItemFrame") + num(3, "x", 2, 4) + num(3, "y", 64, 4) + num(3, "z", 1, 4) +
                   floats("ItemDropChance", {1.0f}) + compound("Item", item("minecraft:diamond")));
    frames += root(text("id", "GlowItemFrame") + num(3, "x", 3, 4) + num(3, "y", 64, 4) + num(3, "z", 1, 4) +
                   compound("Item", item("minecraft:not_a_real_item_zzz")));
    extra.push_back({chunkKey(0, 0, 0x31), frames});
    writeWorld(dir, extra);
}

static void entities() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_entity_test";
    fs::remove_all(dir);

    const string stand = actorId(4, 0x10), painting = actorId(4, 0x11), badPaint = actorId(4, 0x12), cow = actorId(4, 0x13),
                 noPos = actorId(4, 0x14), badDir = actorId(4, 0x15), junk = actorId(4, 0x16), missing = actorId(4, 0x17),
                 weird = actorId(4, 0x18);
    vector<pair<string, string>> rec;
    auto put = [&](const string& id, const string& body) { rec.push_back({"actorprefix" + id, root(body)}); };

    put(stand, text("identifier", "minecraft:armor_stand") + num(4, "UniqueID", -4294967279LL, 8) + floats("Pos", {2.5f, 64.0f, 3.5f}) +
               floats("Rotation", {90.0f, 0.0f}) + compounds("Mainhand", {item("minecraft:diamond_sword")}) +
               compounds("Offhand", {emptyItem()}) +
               compounds("Armor", {item("minecraft:iron_helmet"), emptyItem(), emptyItem(), item("minecraft:leather_boots")}) +
               compound("Pose", num(3, "PoseIndex", 3, 4)) + text("CustomName", "Bob") + num(1, "CustomNameVisible", 1, 1));
    put(painting, text("identifier", "minecraft:painting") + num(4, "UniqueID", -4294967278LL, 8) + floats("Pos", {-10.5f, 70.5f, 8.96875f}) +
                  text("Motive", "Kebab") + num(1, "Direction", 2, 1));
    put(badPaint, text("identifier", "minecraft:painting") + num(4, "UniqueID", 5, 8) + floats("Pos", {0, 0, 0}) + text("Motive", "NotAPainting") + num(1, "Direction", 0, 1));
    put(cow, text("identifier", "minecraft:cow") + num(4, "UniqueID", 6, 8) + floats("Pos", {1, 1, 1}));
    put(noPos, text("identifier", "minecraft:armor_stand") + num(4, "UniqueID", 7, 8));
    put(badDir, text("identifier", "minecraft:painting") + num(4, "UniqueID", 8, 8) + floats("Pos", {0, 0, 0}) + text("Motive", "Pool") + num(1, "Direction", 9, 1));
    rec.push_back({"actorprefix" + junk, string("\x0a\xff\xff garbage", 12)});
    put(weird, text("identifier", "minecraft:armor_stand") + num(4, "UniqueID", 9, 8) + doubles("Pos", {7.0, 65.0, 7.0}) +
               compounds("Mainhand", {item("minecraft:no_such_item_qq", 1)}) + compound("Pose", num(3, "PoseIndex", 99, 4)));

    // chunk 0,0 lists most of them; chunk 1,0 repeats the stand (duplicate); chunk 2,0 lists a missing record
    rec.push_back({digpKey(0, 0), stand + painting + badPaint + cow + noPos + badDir + junk + weird});
    rec.push_back({digpKey(1, 0), stand});
    rec.push_back({digpKey(2, 0), missing + string("abc")});
    // the Nether: its own armor stand is loaded into dimension 1; a repeat of the Overworld stand is a duplicate
    const string netherStand = actorId(4, 0x19);
    put(netherStand, text("identifier", "minecraft:armor_stand") + num(4, "UniqueID", 10, 8) + floats("Pos", {50.5f, 60.0f, 50.5f}));
    { string k = digpKey(3, 3); le(k, 1, 4); rec.push_back({k, netherStand + stand}); }

    // legacy chunk (before 1.18.30): numeric ids, doubles, mixed with a mob
    string legacy;
    legacy += root(num(3, "id", 0x1000 | 61, 4) + num(4, "UniqueID", 100, 8) + doubles("Pos", {80.5, 64.0, 80.5}) + floats("Rotation", {-45.0f, 0.0f}) +
                   compounds("Armor", {emptyItem(), item("minecraft:chainmail_chestplate"), emptyItem(), emptyItem()}));
    legacy += root(num(3, "id", 83, 4) + num(4, "UniqueID", 101, 8) + floats("Pos", {85.0f, 66.0f, 80.03125f}) + text("Motive", "pointer") + num(1, "Direction", 1, 1));
    legacy += root(num(3, "id", 0x1300 | 11, 4) + floats("Pos", {80, 64, 80}));
    rec.push_back({chunkKey(5, 5, 0x32), legacy});
    rec.push_back({chunkKey(6, 6, 0x32), string("\x0a\x00\x00\x08", 4)});   // truncated list

    world(dir, rec);
    loadImportedWorld(dir.string());

    ImportedEntityRecords records = takeImportedEntityRecords();
    CHECK(!records.actors.empty());
    CHECK(records.legacy.size() == 2);

    MapEntityStats st;
    vector<string> lines;
    auto all = parseMapEntities(records, st, [&](const string& s) { lines.push_back(s); });
    for (auto& l : lines) printf("   log: %s\n", l.c_str());

    // 2 modern armor stands (stand, weird) + 1 painting + legacy stand + legacy painting
    CHECK(st.armorStands == 4);
    CHECK(st.paintings == 2);
    CHECK(st.duplicates == 2);                 // chunk 1,0 and the Nether list repeat the stand
    int inNether = 0;
    for (const MapEntity& e : all) inNether += e.dimension == 1;
    CHECK(inNether == 1);
    CHECK(st.missingRecords == 1);
    CHECK(st.otherActors == 2);                // the cow and the legacy cow
    CHECK(st.skipped >= 4);                    // unknown motive, no Pos, bad direction, junk record
    CHECK(all.size() == 6);
    CHECK(!lines.empty());

    const MapEntity *s = nullptr, *p = nullptr, *lp = nullptr, *ls = nullptr, *w = nullptr;
    for (auto& e : all) {
        if (e.kind == MapEntity::Kind::ArmorStand && e.customName == "Bob") s = &e;
        else if (e.kind == MapEntity::Kind::Painting && e.motive == "Kebab") p = &e;
        else if (e.kind == MapEntity::Kind::Painting && e.motive == "pointer") lp = &e;
        else if (e.kind == MapEntity::Kind::ArmorStand && e.chunkX == 5) ls = &e;
        else if (e.kind == MapEntity::Kind::ArmorStand && e.dimension == 0) w = &e;
    }
    CHECK(s && p && lp && ls && w);
    if (!(s && p && lp && ls && w)) return;
    CHECK(s->x == 2.5f && s->y == 64.0f && s->z == 3.5f && s->yaw == 90.0f && s->pose == 3 && s->nameVisible);
    CHECK(s->mainhand.name == "minecraft:diamond_sword" && s->mainhand.count == 1);
    CHECK(s->offhand.count == 0);
    CHECK(s->armor[0].name == "minecraft:iron_helmet" && s->armor[1].count == 0 && s->armor[2].count == 0 && s->armor[3].name == "minecraft:leather_boots");
    CHECK(p->direction == 2 && p->x == -10.5f && p->z == 8.96875f);
    CHECK(lp->direction == 1 && lp->chunkX == 5 && lp->chunkZ == 5);
    CHECK(ls->x == 80.5f && ls->yaw == -45.0f && ls->armor[1].name == "minecraft:chainmail_chestplate");
    CHECK(w->x == 7.0f && w->pose == 0 && w->mainhand.count == 0);   // doubles read, unknown item dropped, bad pose ignored
    for (size_t i = 0; i < all.size(); i++) CHECK(all[i].id == 3000000 + int64_t(i));

    // ---- AddActor bytes ----
    {
        auto pk = mapEntityAddPackets(*s);
        CHECK(pk.size() == 3);   // AddActor, MobEquipment (main hand), MobArmorEquipment; the offhand is empty
        if (pk.size() == 3) {
            Rd r{pk[0]};
            CHECK(r.var() == 13);
            CHECK(r.zz() == s->id && int64_t(r.var()) == s->id);
            CHECK(r.s() == "minecraft:armor_stand");
            CHECK(r.f() == 2.5f && r.f() == 64.0f && r.f() == 3.5f);
            CHECK(r.f() == 0 && r.f() == 0 && r.f() == 0);
            CHECK(r.f() == 0.0f && r.f() == 90.0f && r.f() == 90.0f && r.f() == 90.0f);   // pitch, yaw, head, body
            CHECK(r.var() == 0);                                                          // attributes
            CHECK(r.var() == 3);                                                          // metadata entries
            CHECK(r.var() == 0 && r.var() == 7 && r.u8() == 7);                            // key 0: flags, int64 twice-typed
            const int64_t flags = r.zz();
            CHECK((flags >> 48 & 3) == 3 && (flags >> 14 & 3) == 3 && (flags >> 5 & 1) == 0);
            CHECK(r.var() == 4 && r.var() == 4 && r.u8() == 4 && r.s() == "Bob");
            CHECK(r.var() == 79 && r.var() == 2 && r.u8() == 2 && r.zz() == 3);
            CHECK(r.var() == 0 && r.var() == 0 && r.var() == 0 && r.u8() == 0);          // props, props, links, no passenger block
            CHECK(r.end());
        }
        Rd q{pk[1]};
        CHECK(q.var() == 31 && int64_t(q.var()) == s->id);
        Rd z{pk.back()};
        CHECK(z.var() == 32 && int64_t(z.var()) == s->id);
    }
    // Offhand goes to container 119; a stand with nothing sends only AddActor.
    {
        MapEntity m = *s; m.offhand = s->mainhand; m.customName.clear(); m.pose = 0;
        auto pk = mapEntityAddPackets(m);
        CHECK(pk.size() == 4);
        CHECK(pk[2].back() == 119);
        Rd r{pk[0]}; r.var(); r.zz(); r.var(); r.s(); for (int i = 0; i < 10; i++) r.f(); r.var();   // position, velocity, rotation, head, body; attributes
        CHECK(r.var() == 1);   // only the flags entry
        MapEntity bare = *w;
        CHECK(mapEntityAddPackets(bare).size() == 1);
    }
    // ---- AddPainting / RemoveActor bytes ----
    {
        auto pk = mapEntityAddPackets(*p);
        CHECK(pk.size() == 1);
        Rd r{pk[0]};
        CHECK(r.var() == 22 && r.zz() == p->id && int64_t(r.var()) == p->id);
        CHECK(r.f() == -10.5f && r.f() == 70.5f && r.f() == 8.96875f);
        CHECK(r.zz() == 2 && r.s() == "Kebab" && r.end());
        auto rm = mapEntityRemovePacket(*p);
        Rd d{rm};
        CHECK(d.var() == 14 && d.zz() == p->id && d.end());
    }

    // ---- item frames, through the real chunk path ----
    {
        vector<uint8_t> out;
        appendImportedBlockEntities(out, 0, 0, nullptr);
        CHECK(contains(out, "minecraft:red_wool"));          // numeric id 35 damage 14
        CHECK(!contains(out, string("\x03", 1) + "id"));     // no legacy numeric id left on the frame item
        CHECK(contains(out, string("\x00\x00\xb4\x42", 4))); // ItemRotation 2 -> 90.0 degrees
        CHECK(contains(out, "minecraft:diamond"));           // current-format item untouched
        CHECK(!contains(out, "not_a_real_item_zzz"));        // unknown item: frame shown empty
        CHECK(contains(out, "GlowItemFrame"));
    }

    // The map is read only: nothing in the folder changed.
    fs::remove_all(dir);
}

int main(int argc, char** argv) {
    entities();
    if (argc > 1) {
        const auto before = fs::is_regular_file(argv[1]) ? fs::last_write_time(argv[1]) : fs::file_time_type();
        loadImportedWorld(argv[1]);
        loadMapEntities(takeImportedEntityRecords());
        printf("%zu armor stands/paintings in %s\n", mapEntities().size(), argv[1]);
        for (auto& e : mapEntities())
            printf("  %s at %.2f %.2f %.2f yaw %.1f%s%s\n", e.kind == MapEntity::Kind::Painting ? ("painting " + e.motive).c_str() : "armor stand",
                   e.x, e.y, e.z, e.yaw, e.mainhand.count ? (" holding " + e.mainhand.name).c_str() : "", "");
        CHECK(before == (fs::is_regular_file(argv[1]) ? fs::last_write_time(argv[1]) : fs::file_time_type()));
    }
    printf(failures ? "%d FAILURES\n" : "map entity tests passed\n", failures);
    return failures != 0;
}
