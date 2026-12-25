// Hostile mobs on the flat terrain (chase, melee, arrows, creeper, protection, daylight, difficulty), saving and the
// map's own mobs.
#include "../LBBNet/World/MobCombat.h"
#include "../LBBNet/World/MobExplosion.h"
#include "../LBBNet/World/MobSave.h"
#include "../LBBNet/World/Projectiles.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBBNet/World/WorldState.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Server/Survival.h"
#include "../LBBNet/Server/Tick.h"
#include "../Config/Config.h"
#include "../LBNet/Server/Clients.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace std;

int serverSocket = -1;
static vector<ClientState*> g_clients;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>&) {}
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}
static ServerConfig g_cfg;
const ServerConfig& getConfig() { return g_cfg; }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static ClientState player;
static void place(float x, float z) { player.posX = x; player.posY = 4 + 1.62f; player.posZ = z; }
static void reset() {
    mobs::removeAll();
    projectiles::forgetAll();
    player.vit = ClientState::Vitals();
    player.gameMode = gm::Survival;
    place(8.5f, 0.5f);
}
static void run(int ticks) {
    for (int i = 0; i < ticks; i++) {
        if (player.vit.hurtTicks > 0) player.vit.hurtTicks--;
        projectiles::tick();
        mobs::tick();
    }
}
static int64_t make(const char* type, float x, float z) { return mobs::spawn(type, 0, x, 4, z, 0, 50); }

static Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }

int main() {
    g_cfg.naturalSpawning = false;
    g_cfg.difficulty = 2;
    player.spawned = true;
    player.entityId = 2;
    for (int x = -4; x <= 4; x++) for (int z = -4; z <= 4; z++) player.sentChunks.insert({x, z});
    g_clients.push_back(&player);
    ticking::setDayTime(18000);                     // night

    // Melee mobs chase and hit; creative players are left alone.
    for (const char* type : {"zombie", "spider"}) {
        reset();
        const int64_t id = make(type, 0.5f, 0.5f);
        CHECK(id > 0);
        run(100);
        CHECK(mobs::find(id) && mobs::find(id)->target == 2);
        CHECK(player.vit.health < 20);
        reset();
        player.gameMode = gm::Creative;
        const int64_t calm = make(type, 6.5f, 0.5f);
        run(100);
        CHECK(mobs::find(calm) && mobs::find(calm)->target == 0);
        CHECK(player.vit.health == 20);
    }

    // Skeleton: shoots arrows that hurt, even with pvp off.
    reset();
    g_cfg.pvp = false;
    make("skeleton", 0.5f, 0.5f);
    run(200);
    CHECK(player.vit.health < 20);
    g_cfg.pvp = true;

    // A wall hides the player: not noticed.
    reset();
    for (int z = -12; z <= 12; z++) for (int y = 4; y <= 7; y++) recordBlockEdit(4, y, z, "minecraft:stone");
    int64_t id = make("zombie", 0.5f, 0.5f);
    run(60);
    CHECK(mobs::find(id) && mobs::find(id)->target == 0);
    for (int z = -12; z <= 12; z++) for (int y = 4; y <= 7; y++) recordBlockEdit(4, y, z, "minecraft:air");

    // Creeper with lobby protection: hurts, breaks nothing.
    reset();
    g_cfg.lobbyProtection = true;
    make("creeper", 6.5f, 0.5f);
    run(100);
    CHECK(mobs::all().empty());
    CHECK(player.vit.health < 20);
    CHECK(trueBlockAt(6, 3, 0) != "minecraft:air");

    // Without protection it leaves a hole, but chests and bedrock stay.
    reset();
    g_cfg.lobbyProtection = false;
    recordBlockEdit(7, 4, 1, "minecraft:chest");
    recordBlockEdit(7, 4, -1, "minecraft:bedrock");
    make("creeper", 6.5f, 0.5f);
    run(100);
    CHECK(mobs::all().empty());
    CHECK(trueBlockAt(6, 3, 0) == "minecraft:air");
    CHECK(trueBlockAt(7, 4, 1) == "minecraft:chest");
    CHECK(trueBlockAt(7, 4, -1) == "minecraft:bedrock");

    // Damage scales with difficulty and drops with distance.
    CHECK(mobs::explosionDamage(0, 3, 1, 2) == 43);
    CHECK(mobs::explosionDamage(0, 3, 1, 1) < 43 && mobs::explosionDamage(0, 3, 1, 3) > 43);
    CHECK(mobs::explosionDamage(6, 3, 1, 2) == 0 && mobs::explosionDamage(1, 3, 1, 0) == 0);

    // Daylight burns the undead, not creepers.
    reset();
    player.gameMode = gm::Creative;
    ticking::setDayTime(6000);
    const int64_t z = make("zombie", 20.5f, 20.5f), c = make("creeper", 24.5f, 20.5f);
    run(25);
    CHECK(mobs::find(z) && mobs::find(z)->fireTicks > 0 && mobs::find(z)->health < 20);
    CHECK(mobs::find(c) && mobs::find(c)->fireTicks == 0);
    ticking::setDayTime(18000);

    // Unloaded: frozen.
    reset();
    const int64_t farId = make("zombie", 1000.5f, 1000.5f);
    run(40);
    CHECK(mobs::find(farId) && mobs::find(farId)->x == 1000.5f && mobs::find(farId)->y == 4);

    // Peaceful removes hostiles and keeps animals.
    reset();
    make("zombie", 0.5f, 0.5f);
    make("pig", 2.5f, 0.5f);
    g_cfg.difficulty = 0;
    run(2);
    CHECK(mobs::all().size() == 1 && mobs::all().begin()->second.type == "minecraft:pig");
    g_cfg.difficulty = 2;

    // Saving: per dimension, with data; unknown types survive in the file.
    reset();
    const string dir = (filesystem::temp_directory_path() / "lbcore_mobsave_test").string();
    filesystem::remove_all(dir);
    filesystem::create_directories(dir);
    mobs::loadMobs(dir, {}, true);
    id = make("zombie", 1.5f, 2.5f);
    mobs::find(id)->health = 7;
    mobs::find(id)->name = "Bob";
    mobs::spawn("cow", 1, 3, 40, 3, 0, 50);
    mobs::saveMobs();
    Tag root;
    CHECK(readNbtFile(dir + "/mobs.nbt", root));
    Tag future = root.fields["Mobs"].list.at(0);
    future.fields["Type"].s = "minecraft:from_the_future";
    root.fields["Mobs"].list.push_back(future);
    CHECK(writeNbtFile(dir + "/mobs.nbt", root));
    mobs::removeAll();
    mobs::forgetMobSaveData();
    mobs::loadMobs(dir, {}, true);
    CHECK(mobs::all().size() == 2);
    for (const auto& [i, m] : mobs::all()) {
        if (m.type == "minecraft:zombie") CHECK(m.health == 7 && m.name == "Bob" && m.x == 1.5f && m.dimension == 0);
        else CHECK(m.type == "minecraft:cow" && m.dimension == 1);
    }
    mobs::saveMobs();
    CHECK(readNbtFile(dir + "/mobs.nbt", root) && root.fields["Mobs"].list.size() == 2);    // zombie + unknown
    CHECK(mobs::forgetUnknownMobs() == 1);
    mobs::removeAll();
    mobs::saveMobs();
    mobs::loadMobs(dir, {}, true);
    CHECK(mobs::all().empty());                             // removed mobs stay removed

    // The map's own mobs: legacy numeric id, taken once only.
    ImportedEntityRecords records;
    {
        Tag e; e.type = 10;
        e.fields["id"] = num(3, 0x20 | 0x0B00);
        Tag pos; pos.type = 9; pos.elemType = 5;
        for (float v : {5.5f, 4.0f, 5.5f}) { int32_t b; memcpy(&b, &v, 4); pos.list.push_back(num(5, b)); }
        e.fields["Pos"] = pos;
        const string tmp = dir + "/entity.nbt";
        CHECK(writeNbtFile(tmp, e));
        ifstream in(tmp, ios::binary);
        string bytes((istreambuf_iterator<char>(in)), istreambuf_iterator<char>());
        records.legacy.push_back({{0, 0}, bytes});
        records.legacy.push_back({{9, 9}, string("\x0a\x00\x00garbage", 10)});
    }
    const auto parsed = mobs::parseMapMobs(records);
    CHECK(parsed.size() == 1 && parsed[0].mob.type == "minecraft:zombie");
    filesystem::remove_all(dir);
    filesystem::create_directories(dir);
    mobs::removeAll(); mobs::forgetMobSaveData();
    mobs::loadMobs(dir, parsed, true);
    CHECK(mobs::all().size() == 1);
    mobs::saveMobs();
    mobs::removeAll(); mobs::forgetMobSaveData();
    mobs::loadMobs(dir, parsed, true);
    CHECK(mobs::all().size() == 1);                         // not duplicated
    filesystem::remove_all(dir);

    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("hostile mob tests passed\n");
    return 0;
}
