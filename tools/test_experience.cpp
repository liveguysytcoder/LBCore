// Experience: the level maths, adding / spending, the sources (ores, furnace payout is in test_furnace), death, orbs (fall,
// drift, collect, merge, save) and the saved file. No network: packets are stubbed.
#include "../Config/Config.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Server/Experience.h"
#include "../LBBNet/World/ExperienceOrbs.h"
#include "../LBBNet/World/WorldEdits.h"
#include "../LBNet/Server/Clients.h"
#include <chrono>
#include <cstdio>
#include <thread>

using namespace std;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static int g_attrPackets = 0;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState&, const vector<uint8_t>& p) { if (!p.empty() && p[0] == 29) g_attrPackets++; }   // UpdateAttributes
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static ClientState& player() {
    static ClientState p;
    p = ClientState();
    p.spawned = true; p.receivedAuthInput = true; p.displayName = "T"; p.entityId = 5; p.gameMode = gm::Survival;
    p.posX = 100.5f; p.posY = 70.0f + 1.62f; p.posZ = 100.5f;
    g_clients.assign(1, &p);
    return p;
}
static void runTicks(int n) { for (int i = 0; i < n; i++) { this_thread::sleep_for(chrono::milliseconds(55)); orbs::tick(); } }

int main() {
    getConfig();
    // ---- the level maths (vanilla numbers)
    CHECK(experience::pointsForLevel(0) == 7 && experience::pointsForLevel(15) == 37 && experience::pointsForLevel(16) == 42);
    CHECK(experience::pointsForLevel(30) == 112 && experience::pointsForLevel(31) == 121 && experience::pointsForLevel(50) == 292);
    CHECK(experience::totalAtLevel(0) == 0 && experience::totalAtLevel(1) == 7 && experience::totalAtLevel(16) == 352);
    CHECK(experience::totalAtLevel(30) == 1395 && experience::totalAtLevel(31) == 1507 && experience::totalAtLevel(32) == 1628);
    for (int l = 0; l < 2000; l++) {            // the total is the sum of the level steps, everywhere
        CHECK(experience::totalAtLevel(l + 1) - experience::totalAtLevel(l) == experience::pointsForLevel(l));
        int lv, pt;
        experience::setFromTotal(experience::totalAtLevel(l), lv, pt);
        CHECK(lv == l && pt == 0);
        if (l > 0) { experience::setFromTotal(experience::totalAtLevel(l) - 1, lv, pt); CHECK(lv == l - 1 && pt == experience::pointsForLevel(l - 1) - 1); }
    }
    // ---- adding and spending
    {
        ClientState& p = player();
        experience::add(p, 6);   CHECK(p.xpLevel == 0 && p.xpPoints == 6);
        experience::add(p, 1);   CHECK(p.xpLevel == 1 && p.xpPoints == 0);
        experience::add(p, 100); CHECK(experience::total(p.xpLevel, p.xpPoints) == 107);
        const int before = g_attrPackets;
        experience::add(p, 0);   CHECK(g_attrPackets == before);          // nothing changed: nothing sent
        experience::add(p, 5);   CHECK(g_attrPackets > before);
        experience::add(p, -1000000); CHECK(p.xpLevel == 0 && p.xpPoints == 0);
        experience::setLevels(p, 30);
        CHECK(experience::spendLevels(p, 5) && p.xpLevel == 25);
        CHECK(!experience::spendLevels(p, 26) && p.xpLevel == 25);
        CHECK(!experience::spendLevels(p, -1));
        experience::setLevels(p, -4); CHECK(p.xpLevel == 0);
        experience::add(p, 2000000000); experience::add(p, 2000000000); CHECK(p.xpLevel > 0 && p.xpLevel <= experience::kMaxLevel);
        const float pr = experience::progress(p); CHECK(pr >= 0.0f && pr < 1.0f);
    }
    {   // a damaged save never gives an impossible level
        ClientState& p = player();
        p.xpLevel = -7; p.xpPoints = 5; experience::sanitize(p); CHECK(p.xpLevel == 0 && p.xpPoints == 0);
        p.xpLevel = 99999999; experience::sanitize(p); CHECK(p.xpLevel == 0);
        p.xpLevel = 3; p.xpPoints = 5000; experience::sanitize(p); CHECK(p.xpLevel > 3 && p.xpPoints < experience::pointsForLevel(p.xpLevel));
    }
    // ---- sources
    {
        int lo = 99, hi = -1;
        for (int i = 0; i < 400; i++) { const int v = experience::blockBreakPoints("minecraft:diamond_ore"); lo = min(lo, v); hi = max(hi, v); }
        CHECK(lo == 3 && hi == 7);
        lo = 99; hi = -1;
        for (int i = 0; i < 400; i++) { const int v = experience::blockBreakPoints("minecraft:deepslate_coal_ore"); lo = min(lo, v); hi = max(hi, v); }
        CHECK(lo == 0 && hi == 2);
        lo = 99; hi = -1;
        for (int i = 0; i < 400; i++) { const int v = experience::blockBreakPoints("minecraft:lit_redstone_ore"); lo = min(lo, v); hi = max(hi, v); }
        CHECK(lo == 1 && hi == 5);
        for (const char* n : {"minecraft:lapis_ore", "minecraft:quartz_ore", "minecraft:emerald_ore", "minecraft:deepslate_lapis_ore"}) CHECK(experience::blockBreakPoints(n) >= 2);
        int s = 0; for (int i = 0; i < 100; i++) s += experience::blockBreakPoints("minecraft:mob_spawner"); CHECK(s >= 100 * 15 && s <= 100 * 43);
        CHECK(experience::blockBreakPoints("minecraft:stone") == 0 && experience::blockBreakPoints("minecraft:iron_ore") == 0);
        CHECK(experience::blockBreakPoints("minecraft:something_new_ore") == 0);          // unknown ore: nothing, logged once
        CHECK(experience::blockBreakPoints("") == 0);
        int sum = 0; for (int i = 0; i < 4000; i++) sum += experience::roundedPoints(0.35f);
        CHECK(sum > 1100 && sum < 1700);                                                   // about 0.35 per smelt
        CHECK(experience::roundedPoints(2.0f) == 2 && experience::roundedPoints(0.0f) == 0 && experience::roundedPoints(-1.0f) == 0);
    }
    // ---- orbs: split into vanilla sizes, fall, drift to the player, are collected
    {
        ClientState& p = player();
        const size_t n0 = orbs::count();
        orbs::spawn(kOverworld, 300.5f, 80.0f, 300.5f, 0);         // nothing
        orbs::spawn(kOverworld, 300.5f, 80.0f, 300.5f, -5);
        CHECK(orbs::count() == n0);
        orbs::spawn(kOverworld, 300.5f, 80.0f, 300.5f, 2477 + 37 + 7 + 3 + 1);      // five orbs
        CHECK(orbs::count() == n0 + 5);
        // a far orb is not collected
        runTicks(6);
        CHECK(p.xpLevel == 0 && p.xpPoints == 0);
        // an orb at the player's feet is
        orbs::spawn(kOverworld, p.posX, p.posY - 1.0f, p.posZ, 10);
        runTicks(8);
        CHECK(experience::total(p.xpLevel, p.xpPoints) == 10);
    }
    {   // creative players collect, spectators and the dead do not
        ClientState& p = player(); p.gameMode = gm::Creative;
        orbs::spawn(kOverworld, p.posX, p.posY - 1.0f, p.posZ, 9); runTicks(8);
        CHECK(experience::total(p.xpLevel, p.xpPoints) == 9);
        ClientState& q = player(); q.gameMode = gm::Spectator;
        orbs::spawn(kOverworld, q.posX, q.posY - 1.0f, q.posZ, 9); runTicks(8);
        CHECK(experience::total(q.xpLevel, q.xpPoints) == 0);
        ClientState& d = player(); d.vit.dead = true;
        orbs::spawn(kOverworld, d.posX, d.posY - 1.0f, d.posZ, 9); runTicks(8);
        CHECK(experience::total(d.xpLevel, d.xpPoints) == 0);
        ClientState& o = player(); o.dimension = 1;                                    // another dimension: not collected
        orbs::spawn(kOverworld, o.posX, o.posY - 1.0f, o.posZ, 9); runTicks(8);
        CHECK(experience::total(o.xpLevel, o.xpPoints) == 0);
    }
    // ---- dying
    {
        ClientState& p = player();
        experience::setLevels(p, 10);
        const size_t n0 = orbs::count();
        experience::onDeath(p, true);                       // keep inventory: nothing lost
        CHECK(p.xpLevel == 10 && orbs::count() == n0);
        experience::onDeath(p, false);                      // 10 x 7 = 70 points drop, the level starts again
        CHECK(p.xpLevel == 0 && p.xpPoints == 0 && orbs::count() > n0);
        experience::setLevels(p, 40);
        const size_t n1 = orbs::count();
        experience::onDeath(p, false);                      // never more than 100
        CHECK(p.xpLevel == 0 && orbs::count() > n1);
        Tag saved = orbs::save();
        int total = 0; for (const Tag& t : saved.list) { const Tag* v = t.get("V"); if (v) total += int(v->i); }
        CHECK(total >= 70 + 100 - 10);                      // (some of the first orbs may have been merged or collected: allow a margin)
    }
    // ---- saving orbs
    {
        Tag list; list.type = 9; list.elemType = 10;
        Tag bad; bad.type = 10; bad.fields["V"].type = 3; bad.fields["V"].i = -5; list.list.push_back(bad);          // unreadable: skipped, no crash
        Tag good; good.type = 10;
        good.fields["V"].type = 3; good.fields["V"].i = 37; good.fields["Dim"].type = 3; good.fields["Dim"].i = 0;
        good.fields["x"].type = 5; good.fields["y"].type = 5; good.fields["z"].type = 5; good.fields["Age"].type = 3; good.fields["Age"].i = 5;
        list.list.push_back(good);
        const size_t n0 = orbs::count();
        orbs::load(list);
        CHECK(orbs::count() == n0 + 1);
        orbs::load(Tag());
    }
    if (failures == 0) printf("experience tests passed\n");
    return failures != 0;
}
