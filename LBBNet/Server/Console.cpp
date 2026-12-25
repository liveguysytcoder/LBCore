#include "Console.h"
#include <deque>
#include <iostream>
#include <mutex>

using namespace std;

namespace console {

namespace {
mutex g_mutex;
deque<string> g_lines;
size_t g_dropped = 0;
}

bool readLimitedLine(istream& in, string& line, bool& truncated) {
    line.clear();
    truncated = false;
    int c;
    bool any = false;
    while ((c = in.get()) != EOF) {
        any = true;
        if (c == '\n') return true;
        if (line.size() < kMaxLine) line += char(c);
        else truncated = true;
    }
    return any;                                  // a last line without a newline still counts
}

bool sanitize(string& line) {
    string o;
    for (unsigned char c : line) {
        if (c == '\t') o += ' ';
        else if (c >= 0x20 && c != 0x7F) o += char(c);
    }
    const size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' ');
    line = a == string::npos ? string() : o.substr(a, b - a + 1);
    return !line.empty();
}

bool push(const string& line) {
    lock_guard<mutex> lock(g_mutex);
    if (g_lines.size() >= kMaxQueued) {
        if (g_dropped++ % 50 == 0) cout << "[Console] too many lines at once; some were dropped\n";
        return false;
    }
    g_lines.push_back(line);
    return true;
}

bool pop(string& line) {
    lock_guard<mutex> lock(g_mutex);
    if (g_lines.empty()) return false;
    line = std::move(g_lines.front());
    g_lines.pop_front();
    return true;
}

size_t queued() { lock_guard<mutex> lock(g_mutex); return g_lines.size(); }
void clear() { lock_guard<mutex> lock(g_mutex); g_lines.clear(); g_dropped = 0; }

}  // namespace console
