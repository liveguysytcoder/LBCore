#include "Logger.h"
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <streambuf>
#include <memory>
#include <mutex>
#include <string>

namespace {

std::atomic<bool> g_debugLogs{true};

// Duplicates every character written to std::cout into a second buffer
// (the log file) while still passing it through to the real console. This
// way none of the existing cout<< logging scattered across the project has
// to change — it all gets captured for free once this is installed.
//
// Text is handled one LINE at a time: the file always gets the whole line, the console only gets it when
// debug logs are on or the line is one of the few shown in quiet mode (isQuietConsoleLine). Handing the
// console whole lines also keeps a multi-byte UTF-8 character (an accented gamertag, an emoji) from being
// split across separate console writes, which came out as "?" or boxes on the Windows console.
class TeeStreambuf : public std::streambuf {
public:
    TeeStreambuf(std::streambuf* consoleBuf, std::streambuf* fileBuf)
        : consoleBuf(consoleBuf), fileBuf(fileBuf) {}

    // Writes out what is still waiting (a last line without '\n'). Used at shutdown.
    void flushAll() {
        std::lock_guard<std::mutex> lock(mutex);
        if (pending.size() > emitted) {
            const std::string rest = pending.substr(emitted);
            write(rest, true, true);
        }
        pending.clear();
        emitted = 0;
        consoleBuf->pubsync();
        fileBuf->pubsync();
    }

protected:
    int overflow(int c) override {
        if (c == EOF) return !EOF;
        std::lock_guard<std::mutex> lock(mutex);   // several threads print (signaling, WebRTC)
        addChar(static_cast<char>(c));
        return c;
    }

    std::streamsize xsputn(const char* s, std::streamsize n) override {
        std::lock_guard<std::mutex> lock(mutex);
        for (std::streamsize i = 0; i < n; i++) addChar(s[i]);
        return n;
    }

    int sync() override {
        std::lock_guard<std::mutex> lock(mutex);
        // Unfinished line (cout << "Loading..." << flush): with all logs on it is shown at once, like before.
        if (g_debugLogs.load() && pending.size() > emitted) {
            write(pending.substr(emitted), true, true);
            emitted = pending.size();
        }
        const int c = consoleBuf->pubsync();
        const int f = fileBuf->pubsync();
        return (c == 0 && f == 0) ? 0 : -1;
    }

private:
    void addChar(char c) {
        pending.push_back(c);
        if (c != '\n') return;
        // Complete line. Whatever of it was already written (a flushed partial line) is not written twice, and a
        // line whose start the console has seen is finished there regardless of the mode.
        const bool showOnConsole = emitted > 0 || g_debugLogs.load() || isQuietConsoleLine(pending);
        write(pending.substr(emitted), showOnConsole, true);
        fileBuf->pubsync();       // completed lines reach the disk at once (a copy of the file taken while running is complete)
        if (showOnConsole) consoleBuf->pubsync();
        pending.clear();
        emitted = 0;
    }

    void write(const std::string& text, bool toConsole, bool toFile) {
        if (toFile) fileBuf->sputn(text.data(), static_cast<std::streamsize>(text.size()));
        if (toConsole) consoleBuf->sputn(text.data(), static_cast<std::streamsize>(text.size()));
    }

    std::string pending;       // the current, unfinished line (guarded by mutex)
    size_t emitted = 0;        // how much of `pending` was already written out by sync()
    std::mutex mutex;
    std::streambuf* consoleBuf;
    std::streambuf* fileBuf;
};

// These back the tee for the lifetime of the process, so they're kept at
// namespace scope rather than as locals in initLogger() that would be
// destroyed (and the streambuf left dangling under std::cout) as soon as
// the function returned.
std::ofstream logFileStream;
std::unique_ptr<TeeStreambuf> teeBuf;
std::streambuf* originalCoutBuf = nullptr;

// Puts std::cout back on its original (console) buffer. Registered with
// atexit() so it runs before logFileStream and teeBuf are destroyed —
// static-destruction order across translation units is otherwise
// unspecified, and without this, std::cout's own teardown can end up
// writing through teeBuf after logFileStream has already closed the file,
// which segfaults.
void restoreCoutBuf() {
    if (originalCoutBuf) {
        if (teeBuf) teeBuf->flushAll();  // a last line without '\n' may still be waiting in the tee
        std::cout.rdbuf(originalCoutBuf);
    }
}

} // namespace

void initLogger(const std::string& logFilePath) {
    // std::ios::trunc overwrites any existing file from a previous run, so
    // this log always contains only the current run's output.
    logFileStream.open(logFilePath, std::ios::out | std::ios::trunc);
    if (!logFileStream.is_open()) {
        std::cerr << "[Logger] Failed to open log file: " << logFilePath << "\n";
        return;
    }

    originalCoutBuf = std::cout.rdbuf();
    teeBuf = std::make_unique<TeeStreambuf>(originalCoutBuf, logFileStream.rdbuf());
    std::cout.rdbuf(teeBuf.get());
    std::atexit(restoreCoutBuf);

    std::cout << "[Logger] Logging this run to " << logFilePath << "\n";
}

void setDebugLogs(bool on) { g_debugLogs.store(on); }
bool debugLogsEnabled() { return g_debugLogs.load(); }

bool isQuietConsoleLine(const std::string& line) {
    static const char* const kShown[] = {"[Join] ", "[Leave] ", "[Chat] ", "[Console] ", "[Server] "};
    for (const char* p : kShown)
        if (line.compare(0, std::char_traits<char>::length(p), p) == 0) return true;
    return false;
}
