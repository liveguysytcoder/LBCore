#pragma once
// Complete classic little-endian NBT reader (keeps tag types, which block hashes depend on)
// and a converter to the network (varint) form used on the wire.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct Tag {
    uint8_t type = 0;
    int64_t i = 0;                       // byte/short/int/long, float/double bit patterns
    std::string s;                       // string, byte array
    uint8_t elemType = 0;                // list
    std::vector<Tag> list;               // list, int array, long array
    std::map<std::string, Tag> fields;   // compound

    const Tag* get(const std::string& k) const {
        auto it = fields.find(k);
        return it == fields.end() ? nullptr : &it->second;
    }
};

// Reads one named root tag at `offset`. False if truncated or malformed.
bool readNbt(const uint8_t* data, size_t size, size_t& offset, Tag& out);
// Appends `root` as an unnamed network-NBT root tag.
void writeNetworkNbt(std::vector<uint8_t>& out, const Tag& root);
