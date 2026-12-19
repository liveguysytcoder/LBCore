// Working copy, saved block data and reset. Optional argument: a real map (.mcworld or folder).
#include "../LBBNet/World/MapReader.h"
#include "../LBBNet/World/WorldState.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static string bytes(const string& p) { ifstream f(p, ios::binary); return string(istreambuf_iterator<char>(f), {}); }

int main(int argc, char** argv) {
    const fs::path tmp = fs::temp_directory_path() / "lbcore_state_test";
    fs::remove_all(tmp);
    const string dir = (tmp / "state").string();
    fs::create_directories(dir);

    loadBlockData(dir);
    Tag chest, head;
    CHECK(placedBlockData("minecraft:chest", -1, -60, -17, 0, chest));
    CHECK(placedBlockData("minecraft:player_head", 3, 5, 4, 90, head));
    CHECK(!placedBlockData("minecraft:stone", 0, 0, 0, 0, head) && head.fields.empty());
    CHECK(placedBlockData("minecraft:player_head", 3, 5, 4, 90, head));
    setBlockData(0, chest);
    setBlockData(0, head);
    setBlockData(1, head);          // same position, another dimension
    loadBlockData(dir);             // "restart"
    CHECK(blockDataAt(0, -1, -60, -17) && blockDataAt(0, 3, 5, 4) && blockDataAt(1, 3, 5, 4));
    CHECK(fs::exists(dir + "/dimension_1/block_data.nbt"));
    vector<uint8_t> a, b, c;
    appendBlockData(a, 0, -1, -2);
    appendBlockData(b, 0, -1, -2, 0);
    appendBlockData(c, 0, 5, 5);
    CHECK(!a.empty() && b.empty() && c.empty());
    removeBlockData(0, 3, 5, 4);
    loadBlockData(dir);
    CHECK(!blockDataAt(0, 3, 5, 4) && blockDataAt(1, 3, 5, 4));

    ofstream(dir + "/entities.nbt") << "garbage";
    Tag root;
    CHECK(!readNbtFile(dir + "/entities.nbt", root) && fs::exists(dir + "/entities.nbt.damaged"));

    ofstream(dir + "/block_edits.bin") << "edits";
    CHECK(!applyPendingReset(dir, ""));          // nothing scheduled: nothing happens
    CHECK(fs::exists(dir + "/block_edits.bin"));

    if (argc > 1) {
        const string source = argv[1];
        const bool file = fs::is_regular_file(source);
        const string before = file ? bytes(source) : bytes(source + "/level.dat");
        const string copy = prepareWorkingMap(source, dir);
        CHECK(copy != source && fs::exists(copy));
        CHECK(prepareWorkingMap(source, dir) == copy);
        CHECK(scheduleWorldReset());
        CHECK(!applyPendingReset(dir, source + ".missing"));   // unreadable original: nothing is lost
        CHECK(fs::exists(dir + "/block_edits.bin") && fs::exists(copy));
        CHECK(applyPendingReset(dir, source));
        CHECK(!fs::exists(dir + "/block_edits.bin") && !fs::exists(dir + "/block_data.nbt") && !fs::exists(dir + "/dimension_1"));
        CHECK(fs::exists(dir + "/backup_before_reset/block_edits.bin") && fs::exists(copy));
        CHECK(!fs::exists(dir + "/reset.pending"));
        vector<string> warnings;
        CHECK(!readChunkRecords(readMapFiles(copy), warnings).empty());
        CHECK(before == (file ? bytes(source) : bytes(source + "/level.dat")));
    } else {
        CHECK(scheduleWorldReset());
        CHECK(applyPendingReset(dir, ""));
        CHECK(!fs::exists(dir + "/block_edits.bin") && fs::exists(dir + "/backup_before_reset/block_edits.bin"));
    }
    fs::remove_all(tmp);
    printf(failures ? "%d FAILURES\n" : "world state tests passed\n", failures);
    return failures != 0;
}
