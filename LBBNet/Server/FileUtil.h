#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
  #include "../../LBNet/Platform.h"  // pulls in <windows.h> with winsock2 in the right order
#endif

// Small portable file helpers. None of them throw on file-system errors.

// "mkdir -p": creates `path` and any missing parents. True if the directory exists afterwards.
inline bool makeDirs(const std::string& path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return std::filesystem::is_directory(path, ec);
}

// Atomically moves `tmp` over `dst`, replacing `dst` if it already exists.
inline bool replaceFile(const std::string& tmp, const std::string& dst) {
#ifdef _WIN32
    // std::filesystem::rename does not replace an existing file with every Windows toolchain.
    return MoveFileExW(std::filesystem::path(tmp).c_str(), std::filesystem::path(dst).c_str(),
                       MOVEFILE_REPLACE_EXISTING) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(tmp, dst, ec);
    return !ec;
#endif
}

inline bool removeFile(const std::string& path) {
    std::error_code ec;
    return std::filesystem::remove(path, ec);
}
