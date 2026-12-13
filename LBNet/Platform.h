#pragma once

// The only place that knows which socket API the OS has.
// Include this instead of <sys/socket.h>, <arpa/inet.h>, <netinet/in.h> or <unistd.h>.

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #ifndef NOCRYPT
    #define NOCRYPT   // wincrypt.h redefines names that <openssl/x509.h> also uses (X509_NAME, ...)
  #endif
  #ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
    #define _WINSOCK_DEPRECATED_NO_WARNINGS   // inet_ntoa() in LBNet/Server/Server.cpp
  #endif
  #include <atomic>
  #include <cstdio>
  #include <cstdlib>
  #include <string>
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #ifdef _MSC_VER
    #pragma comment(lib, "ws2_32.lib")
  #endif
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
#endif

#ifndef MSG_NOSIGNAL
  #define MSG_NOSIGNAL 0
#endif

#ifdef _WIN32

using socket_t = SOCKET;
static const socket_t kInvalidSocket = INVALID_SOCKET;

inline int closeSocket(socket_t s) { return ::closesocket(s); }
inline int shutdownSocket(socket_t s) { return ::shutdown(s, SD_BOTH); }

namespace platform_detail {

// Set by platformInstallStopHandler(): how the console handler asks the main loop to stop, and
// how it learns that saving has finished.
inline void (*g_requestStop)() = nullptr;
inline bool (*g_isFinished)() = nullptr;
inline std::atomic<bool> g_consoleClosing{false};

// Runs on a thread Windows creates for the event.
//  Ctrl+C / Ctrl+Break: ask the main loop to stop (it saves, then exits) and swallow the event.
//  Closing the console window / logoff / shutdown: Windows kills the process as soon as this
//  returns (and after about 5 seconds regardless), so wait here, up to 4.5 s, until the main
//  loop has saved everything and shut down.
inline BOOL WINAPI consoleCtrlHandler(DWORD type) {
    switch (type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
            if (g_requestStop) g_requestStop();
            return TRUE;
        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_consoleClosing = true;
            if (g_requestStop) g_requestStop();
            for (int i = 0; i < 90 && g_isFinished && !g_isFinished(); i++) Sleep(50);
            return TRUE;
        default:
            return FALSE;
    }
}

// A click in a console window (QuickEdit selection) freezes every program that writes to it
// until a key is pressed. A server must not stall because someone clicked its window.
inline void disableQuickEdit() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (in != nullptr && in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) {
        mode &= ~static_cast<DWORD>(ENABLE_QUICK_EDIT_MODE);
        mode |= ENABLE_EXTENDED_FLAGS;
        SetConsoleMode(in, mode);
    }
}

// server.properties, worlds/, the log and the identity key are all relative to the working
// directory. Double-click, "Run as administrator" and shortcuts can all start the program in
// another folder (System32 for elevated launches), so move to the folder LBCore.exe is in.
// Set LBCORE_KEEP_CWD=1 to keep the directory the program was started in.
inline void setWorkingDirectoryToExe() {
    const char* keep = std::getenv("LBCORE_KEEP_CWD");
    if (keep && *keep && *keep != '0') return;
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
        if (n == 0) return;
        if (n < path.size()) { path.resize(n); break; }
        if (path.size() > 32768) return;
        path.resize(path.size() * 2);
    }
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    path.resize(slash);
    if (!path.empty() && path.back() == L':') path += L'\\';   // "C:" would mean "current dir of C:"
    SetCurrentDirectoryW(path.c_str());
}

}  // namespace platform_detail

inline void platformInit() {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);  // on failure, socket() fails later and is reported there
    SetConsoleOutputCP(CP_UTF8);        // gamertags in the log lines
    SetConsoleCP(CP_UTF8);              // non-ASCII names typed into console commands
    platform_detail::disableQuickEdit();
    platform_detail::setWorkingDirectoryToExe();
}
inline void platformShutdown() { WSACleanup(); }

// Ctrl+C, Ctrl+Break and closing the console window. `requestStop` must only set a flag the main
// loop polls; `isFinished` must return true once the main loop has saved and shut down.
inline void platformInstallStopHandler(void (*requestStop)(), bool (*isFinished)()) {
    platform_detail::g_requestStop = requestStop;
    platform_detail::g_isFinished = isFinished;
    SetConsoleCtrlHandler(platform_detail::consoleCtrlHandler, TRUE);
}

// When LBCore.exe was started by double-click (it owns its console window alone) and stops
// because of an error, the window would vanish before the message can be read. Wait for Enter.
// Does nothing when started from cmd/PowerShell/a script, when stdin is redirected, or when the
// window is being closed.
inline void platformPauseIfOwnConsole() {
    if (platform_detail::g_consoleClosing) return;
    DWORD mode = 0;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in == nullptr || in == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &mode)) return;
    DWORD pids[2];
    if (GetConsoleProcessList(pids, 2) != 1) return;
    std::fputs("\nPress Enter to close this window...\n", stdout);
    std::fflush(stdout);
    (void)std::getchar();
}

#else

using socket_t = int;
static const socket_t kInvalidSocket = -1;

inline int closeSocket(socket_t s) { return ::close(s); }
inline int shutdownSocket(socket_t s) { return ::shutdown(s, SHUT_RDWR); }

inline void platformInit() {}
inline void platformShutdown() {}
inline void platformPauseIfOwnConsole() {}   // Windows only (double-click: keep the error visible)

#endif
