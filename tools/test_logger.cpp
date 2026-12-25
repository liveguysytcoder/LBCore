// Console log switch: the log FILE always gets every line; the console gets every line (debug logs on) or only
// joins, leaves, chat, console and server lines (debug logs off). No network involved.
#include "../Logging/Logger.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

using namespace std;
namespace fs = std::filesystem;

static int g_fails = 0;
#define CHECK(c) do { if (!(c)) { cerr << "FAIL line " << __LINE__ << ": " #c "\n"; g_fails++; } } while (0)

static string slurp(const fs::path& p) { ifstream f(p, ios::binary); return string(istreambuf_iterator<char>(f), {}); }
static bool has(const string& hay, const string& needle) { return hay.find(needle) != string::npos; }

int main() {
    // Pure rule first.
    CHECK(isQuietConsoleLine("[Join] Steve joined the game\n"));
    CHECK(isQuietConsoleLine("[Leave] Steve left the game"));
    CHECK(isQuietConsoleLine("[Chat] <Steve> hello\n"));
    CHECK(isQuietConsoleLine("[Console] > op Steve\n"));
    CHECK(isQuietConsoleLine("[Server] Ready\n"));
    CHECK(!isQuietConsoleLine("[Bedrock] Packet ID: 0x1e\n"));
    CHECK(!isQuietConsoleLine("[PlaceDebug] reverted\n"));
    CHECK(!isQuietConsoleLine("[Multiplayer] Steve spawned\n"));
    CHECK(!isQuietConsoleLine("\n"));
    CHECK(!isQuietConsoleLine(""));

    // Swap the "real console" for a string before the logger installs its tee on top of it.
    const fs::path file = fs::temp_directory_path() / "lbcore_test_logger.txt";
    // Never destroyed: the logger puts cout back onto this buffer when the process exits (atexit).
    ostringstream& console = *new ostringstream;
    streambuf* real = cout.rdbuf(console.rdbuf());
    initLogger(file.string());
    CHECK(debugLogsEnabled());                         // default: everything

    cout << "[Bedrock] debug one\n";
    setDebugLogs(false);
    CHECK(!debugLogsEnabled());
    cout << "[Bedrock] debug two\n";
    cout << "[Join] Steve joined the game\n";
    cout << "[Chat] <Steve> hi " << 42 << "\n";
    cout << "[Console] > op Steve" << "\n" << "[Multiplayer] noise\n";
    cout << "[Leave] Steve left the game" << endl;
    cout << "[Bedrock] unfinished";                    // no newline yet; nothing may leak while quiet
    cout.flush();
    CHECK(!has(console.str(), "unfinished"));
    cout << " line\n";
    setDebugLogs(true);
    cout << "[Bedrock] debug three\n";
    cout << "[Bedrock] partial" << flush;              // debug on: shown at once, like before
    CHECK(has(console.str(), "[Bedrock] partial"));
    cout << " rest\n";
    setDebugLogs(false);
    cout << "Ünïcode [Bedrock] no prefix match\n";
    cout << "[Chat] <Zoë> héllo 🙂\n";

    const string seen = console.str();
    cout.rdbuf(real);                                  // stop capturing before the tee is torn down by exit
    CHECK(has(seen, "debug one"));
    CHECK(!has(seen, "debug two"));
    CHECK(has(seen, "[Join] Steve joined the game\n"));
    CHECK(has(seen, "[Chat] <Steve> hi 42\n"));
    CHECK(has(seen, "[Console] > op Steve\n"));
    CHECK(!has(seen, "noise"));
    CHECK(has(seen, "[Leave] Steve left the game\n"));
    CHECK(!has(seen, "unfinished"));
    CHECK(has(seen, "debug three"));
    CHECK(has(seen, "[Bedrock] partial rest\n"));      // not duplicated, not cut
    CHECK(!has(seen, "Ünïcode"));
    CHECK(has(seen, "[Chat] <Zoë> héllo 🙂\n"));       // UTF-8 comes through whole

    // Restore cout's tee target for a clean exit; the file has to hold every line, complete, in order.
    cout << flush;
    const string logged = slurp(file);
    CHECK(has(logged, "debug one\n") && has(logged, "debug two\n") && has(logged, "debug three\n"));
    CHECK(has(logged, "[Multiplayer] noise\n"));
    CHECK(has(logged, "[Bedrock] unfinished line\n"));
    CHECK(has(logged, "[Bedrock] partial rest\n"));
    CHECK(has(logged, "Ünïcode [Bedrock] no prefix match\n"));
    CHECK(logged.find("debug one") < logged.find("debug two") && logged.find("debug two") < logged.find("[Join]"));

    error_code ec; fs::remove(file, ec);
    if (g_fails) { cerr << g_fails << " logger test(s) FAILED\n"; return 1; }
    cout << "logger tests passed\n";
    return 0;
}
