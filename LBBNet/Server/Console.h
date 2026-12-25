#pragma once
// ---------------------------------------------------------------------------
// The server console: lines typed into the terminal become operator commands (see Commands.h; the console
// may run every command, including /stop, which is why only whoever has the terminal gets it).
//
// What keeps it safe:
//   * a line is read with a size limit (a pasted megabyte or a binary file cannot eat the memory);
//   * control characters are removed before anything sees the line;
//   * at most kMaxQueued lines wait for the game loop, the rest are dropped with a warning;
//   * the game loop runs at most kMaxPerTick lines per round, so a flood cannot freeze the game;
//   * a command that throws is reported and the server carries on (Server.cpp wraps the call);
//   * when stdin closes the console just ends and the server keeps running.
// ---------------------------------------------------------------------------
#include <cstddef>
#include <istream>
#include <string>

namespace console {

constexpr size_t kMaxLine = 1024;
constexpr size_t kMaxQueued = 64;
constexpr size_t kMaxPerTick = 20;

// Reads one line, keeps at most kMaxLine bytes and throws the rest of the line away. False at end of input.
// `truncated` is set when something was thrown away.
bool readLimitedLine(std::istream& in, std::string& line, bool& truncated);

// Removes control characters (a tab becomes a space) and surrounding blanks. False if nothing is left.
bool sanitize(std::string& line);

// Thread safe: the reader thread pushes, the game loop pops.
bool push(const std::string& line);          // false (and a warning) when the queue is full
bool pop(std::string& line);                 // false when empty
size_t queued();
void clear();

}  // namespace console
