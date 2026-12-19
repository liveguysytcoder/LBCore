#pragma once
// Read-only access to a Bedrock map: a .mcworld/.zip file or an extracted world folder.
// Nothing here ever opens a file for writing. leveldb-mcpe is deliberately NOT used for
// imports, because merely opening a database with it rewrites its log and manifest.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;

struct MapFiles {
    Bytes levelDat;                       // may be empty
    std::map<std::string, Bytes> db;      // file name inside db/ -> contents
};

// Throws std::runtime_error with a readable reason.
MapFiles readMapFiles(const std::string& path);

// Real Mojang chunk keys only (not LBCore's "chunk:x:z" keys, players, villages, ...).
bool isChunkKey(const std::string& key);

// Latest live value of every chunk key. Problems that only lose part of the data are appended to `warnings`.
std::map<std::string, std::string> readChunkRecords(const MapFiles& files, std::vector<std::string>& warnings);

// Same single pass as above, but also returns the entity records ("digp..." and "actorprefix..." keys)
// that readChunkRecords() leaves out. Both maps are cleared first.
void readMapRecords(const MapFiles& files, std::vector<std::string>& warnings,
                    std::map<std::string, std::string>& chunks, std::map<std::string, std::string>& actors);
