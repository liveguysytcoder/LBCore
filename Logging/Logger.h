#pragma once
#include <string>

// Installs a "tee" on std::cout so every line printed from here on lands in
// both the console AND the given log file. The file is opened in truncate
// mode, which discards whatever the previous run wrote — so exactly one
// run's worth of output is ever kept on disk, and it's gone the moment the
// next run starts logging.
//
// The log FILE always receives every line (it is what you attach to a bug report).
// The CONSOLE can be switched between two modes, see setDebugLogs():
//   debug logs ON  (default): every line is shown, as always;
//   debug logs OFF (quiet)  : only the lines worth reading while running a server are shown:
//        [Join] / [Leave]   a player came / went
//        [Chat]             what players say
//        [Console]          the commands typed into the console and their answers
//        [Server]           notices about the server itself (this switch, shutdown ...)
//
// Call initLogger() once, as the very first thing in main(), before anything else prints.
void initLogger(const std::string& logFilePath = "lbcore.log.txt");

// Switches the console between all lines (true) and the quiet view (false). Thread safe.
void setDebugLogs(bool on);
bool debugLogsEnabled();

// True if a console line (with or without the trailing newline) is shown in quiet mode.
bool isQuietConsoleLine(const std::string& line);
