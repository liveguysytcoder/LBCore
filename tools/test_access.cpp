// Whitelist, bans, player limit, server message, console limits and the config keys behind them.
// No network: only the logic in Access.cpp, Console.cpp and Config.cpp is exercised.
#include "../Config/Config.h"
#include "../LBBNet/Server/Access.h"
#include "../LBBNet/Server/Console.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static string g_props;
static void config(const string& text) {
    ofstream(g_props) << text;
    loadConfig(g_props);
}
static string slurp(const fs::path& p) { ifstream f(p, ios::binary); return string(istreambuf_iterator<char>(f), {}); }
static void put(const fs::path& p, const string& text) { ofstream(p, ios::binary) << text; }

static void testWhitelist(const fs::path& dir) {
    joinrules::setDirectory(dir.string());
    joinrules::load();
    CHECK(joinrules::whitelistNames().empty());
    CHECK(joinrules::whitelistAdd("Steve", "2535400000000001") == joinrules::Result::Done);
    CHECK(joinrules::whitelistAdd("steve", "") == joinrules::Result::Already);                  // same player, other spelling
    CHECK(joinrules::whitelistAdd("Alex") == joinrules::Result::Done);                          // by name only
    CHECK(joinrules::whitelistAdd("", "") == joinrules::Result::Invalid);
    CHECK(joinrules::whitelistAdd("Bad", "12ab") == joinrules::Result::Invalid);
    CHECK(joinrules::whitelistAdd(string(100, 'x')) == joinrules::Result::Done);                // too long names are cut, not refused
    CHECK(joinrules::whitelistRemove(string(64, 'x')) == joinrules::Result::Done);
    joinrules::load();                                                                       // "restart": the file is the memory
    CHECK(joinrules::whitelistNames().size() == 2);

    config("white-list=true\n");
    joinrules::load();
    CHECK(joinrules::whitelistActive());
    CHECK(joinrules::checkLogin("Steve", "2535400000000001", false, 0).allowed);
    CHECK(joinrules::checkLogin("STEVE", "2535400000000001", false, 0).allowed);
    CHECK(!joinrules::checkLogin("Steve", "2535400000000999", false, 0).allowed);            // another account with the same name
    CHECK(!joinrules::checkLogin("Herobrine", "2535400000000002", false, 0).allowed);
    CHECK(joinrules::checkLogin("Herobrine", "2535400000000002", true, 0).allowed);          // operators are always let in
    // A name-only entry learns the XUID on first join; after that the name does not matter.
    CHECK(joinrules::checkLogin("Alex", "2535400000000003", false, 0).allowed);
    CHECK(slurp(dir / "whitelist.json").find("2535400000000003") != string::npos);
    CHECK(joinrules::checkLogin("AlexRenamed", "2535400000000003", false, 0).allowed);
    CHECK(!joinrules::checkLogin("Alex", "2535400000000004", false, 0).allowed);             // now bound to the first account

    joinrules::setWhitelistActive(false);
    CHECK(joinrules::checkLogin("Herobrine", "2535400000000002", false, 0).allowed);
    joinrules::load();                                                                       // a command override survives a reload
    CHECK(!joinrules::whitelistActive());
    joinrules::setWhitelistActive(true);
    CHECK(joinrules::whitelistRemove("Steve") == joinrules::Result::Done && joinrules::whitelistRemove("Steve") == joinrules::Result::NotFound);
    CHECK(!joinrules::checkLogin("Steve", "2535400000000001", false, 0).allowed);
    CHECK(joinrules::whitelistRemove("2535400000000003") == joinrules::Result::Done);          // by XUID
}

static void testBans(const fs::path& dir) {
    joinrules::setDirectory(dir.string());
    config("white-list=false\nmax-players=10\n");
    joinrules::setWhitelistActive(false);
    const string nasty = "he said \"bye\" {}[] \\ \xC3\xA9\xE2\x82\xAC\xE2\x9C\x93 \xC2\xA7" "cred";
    CHECK(joinrules::ban("Griefer", "2535400000000010", nasty, "console") == joinrules::Result::Done);
    CHECK(joinrules::ban("griefer", "", "again", "console") == joinrules::Result::Already);
    CHECK(joinrules::ban("Offline Guy", "", "", "Steve") == joinrules::Result::Done);          // names may contain spaces
    CHECK(joinrules::ban("", "", "x", "c") == joinrules::Result::Invalid);
    CHECK(joinrules::ban("Weird", "abc", "x", "c") == joinrules::Result::Invalid);
    joinrules::load();                                                                       // survives a restart, text intact
    joinrules::BanEntry e;
    CHECK(joinrules::isBanned("Griefer", "2535400000000010", &e) && e.reason == nasty && e.by == "console" && !e.date.empty());
    CHECK(joinrules::bans().size() == 2);
    // The ban follows the XUID, not the name; a name-only ban follows the name until the XUID is learned.
    CHECK(!joinrules::checkLogin("Griefer", "2535400000000010", false, 0).allowed);
    CHECK(!joinrules::checkLogin("NewName", "2535400000000010", false, 0).allowed);
    CHECK(joinrules::checkLogin("Griefer", "2535400000000011", false, 0).allowed);           // someone else with that name
    const auto v = joinrules::checkLogin("Griefer", "2535400000000010", false, 0);
    CHECK(v.message.find("banned") != string::npos && v.message.find("Reason:") != string::npos);
    CHECK(!joinrules::checkLogin("offline guy", "2535400000000020", true, 0).allowed);       // operators are not exempt
    CHECK(!joinrules::checkLogin("Offline Guy", "2535400000000020", false, 0).allowed);      // bound now
    CHECK(!joinrules::checkLogin("Someone", "2535400000000020", false, 0).allowed);          // ...so a rename does not help
    CHECK(slurp(dir / "banned-players.json").find("2535400000000020") != string::npos);

    CHECK(joinrules::unban("Griefer") == joinrules::Result::Done && joinrules::unban("Griefer") == joinrules::Result::NotFound);
    CHECK(joinrules::checkLogin("Griefer", "2535400000000010", false, 0).allowed);
    CHECK(joinrules::unban("2535400000000020") == joinrules::Result::Done);                    // by XUID
    CHECK(joinrules::bans().empty());
    joinrules::load();
    CHECK(joinrules::bans().empty());
}

static void testLimit() {
    config("max-players=3\n");
    CHECK(joinrules::checkLogin("A", "2535400000000030", false, 2).allowed);
    const auto full = joinrules::checkLogin("B", "2535400000000031", false, 3);
    CHECK(!full.allowed && full.serverFull);
    CHECK(joinrules::checkLogin("Op", "2535400000000032", true, 3).allowed);               // operators can always get in
    CHECK(joinrules::checkLogin("B", "2535400000000031", false, 2).allowed);
    config("max-players=0\n");   CHECK(getConfig().maxPlayers == 1);                    // 0 would lock everybody out
    config("max-players=-7\n");  CHECK(getConfig().maxPlayers == 1);
    config("max-players=99999\n"); CHECK(getConfig().maxPlayers == 1000);
    config("max-players=12\n");  CHECK(getConfig().maxPlayers == 12);
    config("max-players=lots\n"); CHECK(getConfig().maxPlayers == 12);                  // garbage: the old value stays
    config("max-players=10\n");
}

static void testDamagedFiles(const fs::path& dir) {
    joinrules::setDirectory(dir.string());
    put(dir / "banned-players.json", "[ {\"name\":\"X\", \"reason\": \"broken");           // cut off in the middle
    put(dir / "whitelist.json", "this is not json at all");
    joinrules::load();
    CHECK(joinrules::bans().empty() && joinrules::whitelistNames().empty());
    CHECK(fs::exists(dir / "banned-players.json.bad") && fs::exists(dir / "whitelist.json.bad"));
    CHECK(slurp(dir / "whitelist.json.bad") == "this is not json at all");               // kept, not overwritten
    CHECK(joinrules::ban("Fresh", "", "", "c") == joinrules::Result::Done);                    // and the list is usable again
    joinrules::load();
    CHECK(joinrules::bans().size() == 1);
    joinrules::unban("Fresh");

    // A hand-written file: extra blanks, missing fields, an unknown key, a bad XUID, an empty entry.
    put(dir / "whitelist.json", "[\n {\"name\" : \"Hand\"},\n {\"name\":\"WithXuid\",\"xuid\":\"2535400000000040\",\"note\":\"hi\",\"n\":5,\"o\":{\"a\":[1,2]}},\n {\"name\":\"BadXuid\",\"xuid\":\"zzz\"},\n {}\n]\n");
    joinrules::load();
    CHECK(joinrules::whitelistNames().size() == 2);
    put(dir / "whitelist.json", "   \n");                                                  // a blank file is just empty
    joinrules::load();
    CHECK(joinrules::whitelistNames().empty() && !fs::exists(dir / "whitelist.json.bad.bad"));
    put(dir / "whitelist.json", "[]");
    joinrules::load();
    CHECK(joinrules::whitelistNames().empty());
    fs::remove(dir / "whitelist.json"); fs::remove(dir / "banned-players.json");
    joinrules::load();                                                                       // no files at all
    CHECK(joinrules::bans().empty());
}

static void testText() {
    CHECK(joinrules::cleanText("  a\tb\x01\x07 c\n\x7F ", 100) == "a b c");
    CHECK(joinrules::cleanText(string(300, 'a'), 200).size() == 200);
    const string cut = joinrules::cleanText("ab\xC3\xA9", 3);                                // would end inside the e-acute
    CHECK(cut == "ab");
    CHECK(joinrules::cleanText("\xE2\x82\xAC\xE2\x82\xAC", 4) == "\xE2\x82\xAC");
    CHECK(joinrules::formatServerMessage("Hi {player}! {online}/{max}\\nSecond {unknown} {player", "Steve", 3, 10) == "Hi Steve! 3/10\nSecond {unknown} {player");
    CHECK(joinrules::formatServerMessage("", "Steve", 1, 1).empty());
    config("server-message=Welcome {player}\\nRules: be nice\n");
    CHECK(getConfig().serverMessage == "Welcome {player}\\nRules: be nice");
    config("server-message=\n");
    CHECK(getConfig().serverMessage.empty());
    config(string("server-message=") + string(5000, 'x') + "\n");
    CHECK(getConfig().serverMessage.size() == 1000);
}

static void testConsole() {
    console::clear();
    // A pasted megabyte on one line: bounded memory, flagged, the next line is still read.
    string big(1000000, 'a');
    istringstream in(big + "\nstop\nlast line no newline");
    string line; bool truncated = false;
    CHECK(console::readLimitedLine(in, line, truncated) && truncated && line.size() == console::kMaxLine);
    CHECK(console::readLimitedLine(in, line, truncated) && !truncated && line == "stop");
    CHECK(console::readLimitedLine(in, line, truncated) && line == "last line no newline");
    CHECK(!console::readLimitedLine(in, line, truncated));
    string s = "  \x1b[31mkick\tSteve\x00 now\x7f  ";
    s.assign("  \x1b[31mkick\tSteve now\x7f \r", 24);
    CHECK(console::sanitize(s) && s == "[31mkick Steve now");
    string blank = " \t\r ";
    CHECK(!console::sanitize(blank));
    // The queue is bounded and ordered.
    for (size_t i = 0; i < console::kMaxQueued + 10; i++) console::push("cmd" + to_string(i));
    CHECK(console::queued() == console::kMaxQueued);
    string out;
    CHECK(console::pop(out) && out == "cmd0");
    CHECK(console::push("late") && console::queued() == console::kMaxQueued);
    console::clear();
    CHECK(!console::pop(out) && console::queued() == 0);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_access_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    g_props = (dir / "server.properties").string();
    ofstream(g_props) << "";
    CHECK(getConfig().maxPlayers >= 1);
    {   // a freshly generated server.properties documents the new keys with their defaults
        const string fresh = (dir / "fresh.properties").string();
        loadConfig(fresh);
        const string text = slurp(fresh);
        CHECK(text.find("white-list=false") != string::npos && text.find("server-message=Welcome to the server, {player}!") != string::npos);
        CHECK(text.find("max-players=") != string::npos);
    }
    for (const char* d : {"a", "b", "c"}) fs::create_directories(dir / d);
    testWhitelist(dir / "a");
    testBans(dir / "b");
    testLimit();
    testDamagedFiles(dir / "c");
    testText();
    testConsole();
    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "access tests passed\n", failures);
    return failures != 0;
}
