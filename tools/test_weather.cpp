// Weather: what each client is sent (by dimension), the natural cycle, /weather and /gamerule, saving and lightning.
// No network: packets are recorded.
#include "../Config/Config.h"
#include "../LBBNet/Packets/DataTypeHelper.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Server/Tick.h"
#include "../LBBNet/Server/Weather.h"
#include "../LBBNet/World/Dimension.h"
#include "../LBNet/Server/Clients.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace std;
namespace fs = std::filesystem;

int serverSocket = -1;
static vector<ClientState*> g_clients;
static vector<pair<ClientState*, vector<uint8_t>>> g_sent;
void forEachClient(const function<void(ClientState&)>& f) { for (ClientState* c : g_clients) f(*c); }
void queueGamePacket(ClientState& to, const vector<uint8_t>& p) { g_sent.push_back({&to, p}); }
void flushGamePackets(int, sockaddr_in, ClientState&) {}
void broadcastPoseIfChanged(ClientState&) {}
void handleRespawnRequest(int, sockaddr_in, ClientState&) {}

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

// The weather events sent to `to` since the last call, in order: 3001 rain, 3002 thunder, 3003 / 3004 stop.
static vector<int> events(const ClientState& to) {
    vector<int> out;
    for (const auto& s : g_sent) {
        if (s.first != &to || s.second.empty() || s.second[0] != 25) continue;
        size_t o = 1;
        const int32_t ev = readZigZag32(s.second, o);
        if (ev < 3001 || ev > 3004) continue;
        o += 12;                                               // position
        const int32_t data = readZigZag32(s.second, o);
        CHECK(data == (ev <= 3002 ? 65535 : 0) && o == s.second.size());
        out.push_back(ev);
    }
    return out;
}
static int count(uint8_t id) { int n = 0; for (const auto& s : g_sent) if (!s.second.empty() && s.second[0] == id) n++; return n; }
static const vector<int> kClear = {3003, 3004}, kRain = {3001, 3004}, kThunder = {3001, 3002};

static ClientState player(const string& name, int dimension) {
    ClientState p;
    p.spawned = true; p.receivedAuthInput = true; p.displayName = name; p.dimension = dimension; p.gameMode = gm::Survival;
    p.posX = 100.5f; p.posY = 6.0f; p.posZ = 100.5f;
    return p;
}
struct Result { int successCount = 0; string text; };
static Result console(const string& line) {
    vector<string> a;
    istringstream in(line);
    for (string w; in >> w;) a.push_back(w);
    if (!a.empty() && a[0][0] == '/') a[0].erase(0, 1);
    Result r;
    for (const weather::Reply& m : a[0] == "gamerule" ? weather::gameruleCommand(a) : weather::weatherCommand(a)) {
        r.successCount += m.ok;
        if (r.text.empty()) r.text = m.text;
    }
    return r;
}

int main() {
    getConfig();
    const string dir = "test_weather_state";
    fs::remove_all(dir);
    fs::create_directories(dir);
    weather::seed(1);
    weather::load(dir);
    CHECK(weather::kind() == weather::Kind::Clear && weather::cycle() && weather::rainTime() >= 12000);

    ClientState over = player("Over", kOverworld), nether = player("Nether", kNether), end = player("End", kEnd);
    ClientState loading = player("Loading", kOverworld);
    loading.receivedAuthInput = false;
    g_clients = {&over, &nether, &end, &loading};

    // ---- who is sent what
    weather::sync();
    CHECK(events(over) == kClear && events(nether) == kClear && events(end) == kClear && events(loading).empty());
    g_sent.clear();
    weather::sync();
    CHECK(g_sent.empty());                                     // nothing changed, nothing sent
    CHECK(console("weather rain 100").successCount == 1);
    CHECK(events(over) == kRain && events(nether).empty() && events(end).empty() && events(loading).empty());
    g_sent.clear();
    loading.receivedAuthInput = true;
    weather::sync();
    CHECK(events(loading) == kRain);

    // ---- changing dimension: off outside the Overworld, back on return, and only once loading is over
    g_sent.clear();
    over.dimension = kNether; over.dimensionPending = true;
    weather::sync();
    CHECK(g_sent.empty());
    over.dimensionPending = false;
    weather::sync();
    CHECK(events(over) == kClear);
    g_sent.clear();
    over.dimension = kOverworld; over.dimensionPending = true;
    weather::sync();
    over.dimensionPending = false;
    weather::sync();
    CHECK(events(over) == kRain);

    // ---- a set duration runs out
    g_sent.clear();
    for (int i = 0; i < 99; i++) weather::tick();
    CHECK(weather::raining());
    weather::tick();
    CHECK(!weather::raining() && events(over) == kClear);

    // ---- the natural cycle: rain and thunder come and go by themselves, thunder only shows with rain
    int rainTicks = 0, thunderTicks = 0;
    bool consistent = true;
    g_clients.clear();
    for (int i = 0; i < 2000000; i++) {
        weather::tick();
        rainTicks += weather::raining(); thunderTicks += weather::thundering();
        if (weather::thundering() && !weather::raining()) consistent = false;
    }
    CHECK(consistent && rainTicks > 50000 && rainTicks < 800000 && thunderTicks > 0 && thunderTicks < rainTicks);

    // ---- commands
    CHECK(console("weather thunder").successCount == 1 && weather::thundering() && weather::rainTime() >= 6000 && weather::rainTime() <= 18000);
    CHECK(console("weather query").text == "Weather state is: thunder");
    CHECK(console("/weather CLEAR 0").successCount == 1 && weather::kind() == weather::Kind::Clear);
    for (const char* bad : {"weather", "weather snow", "weather rain -1", "weather rain 1000001", "weather rain 5s", "weather rain 5 5",
                            "gamerule", "gamerule pvp false", "gamerule doweathercycle maybe"})
        CHECK(console(bad).successCount == 0);
    CHECK(weather::kind() == weather::Kind::Clear);

    weather::set(weather::Kind::Rain, 50);

    // ---- cycle off: the weather stays
    CHECK(console("gamerule doWeatherCycle false").successCount == 1 && !weather::cycle());
    for (int i = 0; i < 1000; i++) weather::tick();
    CHECK(weather::raining());
    CHECK(console("gamerule dodaylightcycle false").successCount == 1 && !ticking::daylightCycle());

    // ---- saving
    console("weather thunder 5000");
    for (int i = 0; i < 10; i++) weather::tick();
    weather::save();
    weather::load(dir);
    CHECK(weather::thundering() && !weather::cycle() && weather::rainTime() == 5000 && weather::thunderTime() == 5000);
    console("weather rain 7000");                              // replaces the existing file
    weather::load(dir);
    CHECK(weather::kind() == weather::Kind::Rain && weather::rainTime() == 7000);
    { ofstream f(dir + "/weather_state.txt"); f << "junk"; }
    weather::load(dir);
    CHECK(weather::kind() == weather::Kind::Clear && weather::cycle());

    // ---- lightning: near an Overworld player, on the ground, removed again
    ClientState a = player("A", kOverworld), b = player("B", kNether);
    g_clients = {&b};
    CHECK(!weather::strikeNearSomeone());                      // nobody in the Overworld
    g_clients = {&a, &b};
    CHECK(!weather::strikeNearSomeone());                      // no terrain sent yet
    for (int x = 0; x < 12; x++) for (int z = 0; z < 12; z++) a.sentChunks.insert({x, z});
    weather::set(weather::Kind::Clear, 100000);
    g_sent.clear();
    CHECK(weather::strikeNearSomeone());
    CHECK(count(13) == 1 && count(86) == 2);                   // AddActor, two sounds
    for (const auto& s : g_sent) CHECK(s.first == &a);
    for (int i = 0; i < 9; i++) weather::tick();
    CHECK(count(14) == 0);
    weather::tick();
    CHECK(count(14) == 2);                                     // RemoveActor to both
    g_sent.clear();
    for (int i = 0; i < 5000; i++) weather::tick();
    CHECK(count(13) == 0);                                     // no lightning without a thunderstorm
    weather::set(weather::Kind::Thunder, 100000);
    for (int i = 0; i < 5000; i++) weather::tick();
    CHECK(count(13) > 0);

    fs::remove_all(dir);
    if (failures) { printf("%d weather test(s) FAILED\n", failures); return 1; }
    printf("weather tests passed\n");
    return 0;
}
