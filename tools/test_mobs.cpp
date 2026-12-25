// Server mobs (World/Mobs.h): everything that works without a client.
#include "../LBBNet/World/Mobs.h"
#include <cmath>
#include <iostream>

using namespace std;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { failures++; cout << "FAILED line " << __LINE__ << ": " #x "\n"; } } while (0)

int main() {
    CHECK(mobs::resolveType("PIG") == "minecraft:pig");
    CHECK(mobs::resolveType("minecraft:cow") == "minecraft:cow");
    CHECK(mobs::resolveType("dragon").empty());

    CHECK(mobs::spawn("pig", 0, 1, 64, 1, 0, 0) == 0);              // limit 0
    CHECK(mobs::spawn("pig", 7, 1, 64, 1, 0, 9) == 0);              // unknown dimension
    CHECK(mobs::spawn("pig", 0, NAN, 64, 1, 0, 9) == 0);
    const int64_t a = mobs::spawn("pig", 0, -0.5f, 64, 1, 0, 2);    // chunk -1, 0
    const int64_t b = mobs::spawn("pig", 1, 1, 64, 1, 0, 2);        // Nether
    CHECK(a && b && a != b);
    CHECK(mobs::spawn("pig", 0, 1, 64, 1, 0, 2) == 0);              // full

    set<pair<int32_t, int32_t>> chunks{{-1, 0}, {0, 0}}, none;
    int shows = 0, hides = 0;
    auto emit = [&](int64_t, const mobs::Mob* m, int64_t) { if (m) shows++; else hides++; };
    vector<mobs::Viewer> v{{2, 0, &chunks}, {3, 0, &chunks}, {4, 1, &chunks}};

    map<int64_t, int> served;
    for (int i = 0; i < 3; i++)                                     // one per call: everyone gets a turn
        CHECK(mobs::sync(v, 1, [&](int64_t who, const mobs::Mob* m, int64_t id) {
            served[who]++; CHECK(m && id == (who == 4 ? b : a)); }) == 1);
    CHECK(served[2] == 1 && served[3] == 1 && served[4] == 1);
    CHECK(mobs::sync(v, 9, emit) == 0);                             // nothing is sent twice

    v[0].chunks = &none;                                            // moved away
    CHECK(mobs::sync(v, 9, emit) == 1 && hides == 1);
    v[0].chunks = &chunks;                                          // and back
    CHECK(mobs::sync(v, 9, emit) == 1 && shows == 1);

    mobs::forgetViewer(2);                                          // dimension change there and back
    CHECK(mobs::sync(v, 9, emit) == 1 && shows == 2);
    CHECK(mobs::sync({v[1], v[2]}, 9, emit) == 0);                  // player 2 left
    CHECK(mobs::sync(v, 9, emit) == 1 && shows == 3);               // a new connection starts empty

    hides = 0;
    CHECK(mobs::remove(a) && !mobs::remove(a) && mobs::newestId() == b);
    CHECK(mobs::sync(v, 9, emit) == 2 && hides == 2);
    CHECK(mobs::removeAll() == 1 && mobs::newestId() == 0);
    CHECK(mobs::sync(v, 9, emit) == 1 && hides == 3);

    // Floor at y 63, a slab at x 1, a full block at x 2, nothing at x 3.
    auto top = [](int32_t x, int32_t y, int32_t) -> float {
        if (x == 3) return 0;
        if (y == 63) return 1;
        if (y == 64 && x == 1) return 0.5f;
        if (y == 64 && x == 2) return 1;
        return 0;
    };
    float y = 0;
    CHECK(mobs::findFooting(0, 70, 0, -64, 319, top, y) && y == 64);
    CHECK(mobs::findFooting(1, 64.5f, 0, -64, 319, top, y) && y == 64.5f);
    CHECK(!mobs::findFooting(2, 64, 0, -64, 319, top, y));
    CHECK(!mobs::findFooting(3, 64, 0, -64, 319, top, y));

    mobs::Mob sample;
    sample.id = 5000000; sample.type = "minecraft:pig"; sample.x = 1; sample.y = 64; sample.z = 1;
    const vector<uint8_t> add = mobs::addPacket(sample);
    CHECK(!add.empty() && add[0] == 13);
    CHECK((mobs::removePacket(1) == vector<uint8_t>{14, 2}));

    if (failures) return 1;
    cout << "mob tests passed\n";
    return 0;
}
