#include "LevelChunkPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "BlockHash.h"
#include "../World/WorldStorage.h"
#include "../World/ImportedWorld.h"
#include "../World/WorldEdits.h"
#include "../World/WorldState.h"
#include "../World/Liquids.h"
#include <algorithm>
#include <climits>
#include <iostream>
#include <unordered_map>

using namespace std;

// ---------------------------------------------------------------------------
// How terrain reaches the client, and what was wrong before
//
// This packet used to send a "request mode" header (sub_chunk_count = 0 plus a
// present SubChunkLimit) while putting the terrain INLINE in the payload. Those
// contradict each other: request mode means "the client will now send
// SubChunkRequest packets, and this payload holds only biomes". The earlier
// conclusion "the client never requests sub-chunks, so terrain must be inline"
// came from a capture made with a bot client -- a bot never renders, so it
// never sends requests. A real client does, and would find sub-chunk bytes
// where it expected biome data.
//
// The serialisers were also malformed for the real client (checked by running
// a port of Dragonfly's chunk decoder, which supports 1.26.50, over the bytes):
//   * version-9 sub-chunks need a Y-index byte after the storage count;
//   * the palette entry count is a ZIGZAG varint, and is omitted entirely for a
//     0-bit (uniform) storage;
//   * the biome column is one storage per sub-chunk section (24 in the
//     overworld), not a single one.
// Chunks are now sent INLINE (header: sub_chunk_count = N, no SubChunkLimit),
// the same way PocketMine does. Payload layout:
//   N x sub-chunk (lowest index first) | 24 x biome storage | border count (0)
// ---------------------------------------------------------------------------

void appendEmptySubChunk(vector<uint8_t>& buf, int8_t yIndex) {
    buf.push_back(9);                          // sub-chunk version
    buf.push_back(0);                          // no storage layers: all air
    buf.push_back(static_cast<uint8_t>(yIndex));
}

void appendTerrainSubChunk(vector<uint8_t>& buf, int8_t yIndex, int32_t chunkX, int32_t chunkZ) {
    buf.push_back(9);                          // sub-chunk version
    const size_t layerCountPos = buf.size();
    buf.push_back(1);                          // storage layer count (becomes 2 below when water sits inside a block)
    buf.push_back(static_cast<uint8_t>(yIndex)); // Y index (signed sub-chunk coordinate)

    // Palette is now built dynamically instead of a fixed 4 entries
    // (air/bedrock/dirt/grass): a placed or broken block (see WorldEdits.h)
    // can introduce any name from ItemLookup's "safe placeable" set into a
    // given chunk, and the palette has to actually contain whatever names
    // are really present in it, or the index bytes below would point at
    // entries that don't exist.
    // Palette keyed by block HASH (not name): a placed stair/log/slab carries its full state in its hash.
    vector<int32_t> paletteHashes;
    unordered_map<int32_t, uint16_t> hashToIndex;
    auto ensureIndex = [&](int32_t hash) -> uint16_t {
        auto it = hashToIndex.find(hash);
        if (it != hashToIndex.end()) return it->second;
        uint16_t idx = static_cast<uint16_t>(paletteHashes.size());
        paletteHashes.push_back(hash);
        hashToIndex[hash] = idx;
        return idx;
    };
    const int32_t airH = defaultBlockHash("minecraft:air"), bedrockH = defaultBlockHash("minecraft:bedrock"),
                  dirtH = defaultBlockHash("minecraft:dirt"), grassH = defaultBlockHash("minecraft:grass_block");
    ensureIndex(airH); ensureIndex(bedrockH); ensureIndex(dirtH); ensureIndex(grassH);

    vector<uint16_t> indices;
    indices.reserve(16 * 16 * 16);
    for (int x = 0; x < 16; x++) {
        for (int z = 0; z < 16; z++) {
            for (int y = 0; y < 16; y++) {
                int32_t worldX = chunkX * 16 + x;
                int32_t worldY = static_cast<int32_t>(yIndex) * 16 + y;
                int32_t worldZ = chunkZ * 16 + z;
                string name; int32_t h;
                if (!blockEditAt(worldX, worldY, worldZ, name, h)) {
                    if (y == 0) h = bedrockH; else if (y <= 2) h = dirtH; else if (y == 3) h = grassH; else h = airH;
                }
                indices.push_back(ensureIndex(h));
            }
        }
    }

    int bitsPerBlock = 1;
    while ((1 << bitsPerBlock) < static_cast<int>(paletteHashes.size())) bitsPerBlock++;
    // Bedrock only has storages of 1,2,3,4,5,6,8 or 16 bits per block (7 and 9-15 do not exist).
    if (bitsPerBlock == 7) bitsPerBlock = 8; else if (bitsPerBlock > 8) bitsPerBlock = 16;
    const int blocksPerWord = 32 / bitsPerBlock;
    const int totalBlocks = 16 * 16 * 16; // 4096
    const int wordCount = (totalBlocks + blocksPerWord - 1) / blocksPerWord;

    buf.push_back(static_cast<uint8_t>((bitsPerBlock << 1) | 1)); // storage header (network flag set)

    for (int w = 0; w < wordCount; w++) {
        uint32_t word = 0;
        for (int j = 0; j < blocksPerWord; j++) {
            int pos = w * blocksPerWord + j;
            uint32_t v = (pos < totalBlocks) ? indices[pos] : 0;
            word |= (v & ((1u << bitsPerBlock) - 1)) << (j * bitsPerBlock);
        }
        buf.push_back(word & 0xFF);
        buf.push_back((word >> 8) & 0xFF);
        buf.push_back((word >> 16) & 0xFF);
        buf.push_back((word >> 24) & 0xFF);
    }

    writeZigZag32(buf, static_cast<int32_t>(paletteHashes.size())); // palette entry count: ZIGZAG varint
    for (int32_t hash : paletteHashes) writeZigZag32(buf, hash);

    // Second layer: the water inside waterlogged blocks (see World/Liquids.h). Only written when this sub-chunk has some.
    if (liquid::chunkHasLayer1(chunkX, chunkZ)) {
        vector<int32_t> l1(4096, airH);
        bool any = false;
        for (int x = 0; x < 16; x++) for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) {
            int32_t h;
            if (liquid::layer1Override(chunkX * 16 + x, int32_t(yIndex) * 16 + y, chunkZ * 16 + z, h) && h != airH) {
                l1[size_t(x * 256 + z * 16 + y)] = h;
                any = true;
            }
        }
        if (any) {
            buf[layerCountPos] = 2;
            vector<int32_t> pal;
            unordered_map<int32_t, uint32_t> ix;
            vector<uint32_t> idx;
            for (int32_t h : l1) {
                auto r = ix.emplace(h, uint32_t(pal.size()));
                if (r.second) pal.push_back(h);
                idx.push_back(r.first->second);
            }
            int bits = 1;
            while ((1u << bits) < pal.size()) bits++;
            if (bits == 7) bits = 8; else if (bits > 8) bits = 16;
            const int per = 32 / bits;
            buf.push_back(uint8_t(bits << 1 | 1));
            for (int w = 0; w < 4096; w += per) {
                uint32_t word = 0;
                for (int j = 0; j < per && w + j < 4096; j++) word |= idx[size_t(w + j)] << (j * bits);
                for (int b = 0; b < 4; b++) buf.push_back(uint8_t(word >> (8 * b)));
            }
            writeZigZag32(buf, int32_t(pal.size()));
            for (int32_t h : pal) writeZigZag32(buf, h);
        }
    }
}

void appendBiomeColumn(vector<uint8_t>& buf) {
    // First storage: uniform (0 bits per entry) with the network flag set. A
    // 0-bit storage has no index words and NO palette count -- just the value.
    buf.push_back(static_cast<uint8_t>((0 << 1) | 1));
    // Biome id 1 = plains (legacy numeric id), as a ZIGZAG varint.
    writeZigZag32(buf, 1);
    // Every other section: "same as the previous storage" (0x7F << 1 | 1).
    for (int i = 1; i < kOverworldSubChunkSections; i++) buf.push_back(0xFF);
}

namespace {
// Chunks saved by earlier versions are in the old, malformed layout, which
// begins 09 01 05 (one populated sub-chunk with no Y index). Every payload
// written by this version begins with the empty sub-chunk for the lowest index
// (09 00 FC), so that is used to recognise -- and discard -- stale saves
// instead of sending the client broken data forever.
bool isCurrentPayloadFormat(const vector<uint8_t>& p) {
    return p.size() >= 3 && p[0] == 9 && p[1] == 0 &&
           p[2] == static_cast<uint8_t>(kLowestSubChunkIndex);
}
// Payload for a chunk of an imported map, with this server's block edits laid over it.
// Returns the number of sub-chunks it starts with (from y = -64 upwards).
uint32_t buildImportedPayload(vector<uint8_t>& out, int32_t chunkX, int32_t chunkZ) {
    const int lowest = dimensionMinY() >> 4, highest = dimensionMaxY() >> 4;
    int top = max(importedTopSubChunk(chunkX, chunkZ), lowest);
    BlockOverride over;
    if (chunkHasEdits(chunkX, chunkZ)) {
        for (int x = chunkX * 16; x < chunkX * 16 + 16; x++) {
            for (auto it = blockEdits().lower_bound({x, INT32_MIN, INT32_MIN});
                 it != blockEdits().end() && get<0>(it->first) == x; ++it) {
                if ((get<2>(it->first) >> 4) == chunkZ) top = max(top, min(get<1>(it->first) >> 4, highest));
            }
        }
        over = [](int32_t x, int32_t y, int32_t z, int32_t& h) { string n; return blockEditAt(x, y, z, n, h); };
    }
    BlockOverride over1;   // the water inside waterlogged blocks
    if (liquid::chunkHasLayer1(chunkX, chunkZ))
        over1 = [](int32_t x, int32_t y, int32_t z, int32_t& h) { return liquid::layer1Override(x, y, z, h); };
    for (int y = lowest; y <= top; y++) appendImportedSubChunk(out, chunkX, chunkZ, y, over, over1);
    appendImportedBiomes(out, chunkX, chunkZ); // the map's own biomes: grass, foliage, water and fog colours
    writeVarInt(out, 0); // Border blocks
    appendImportedBlockEntities(out, chunkX, chunkZ, [](int32_t x, int32_t y, int32_t z) {
        string n;
        return blockEditAt(x, y, z, n) || blockDataAt(currentDimension(), x, y, z);   // a saved entity replaces the map's
    });
    appendBlockData(out, currentDimension(), chunkX, chunkZ);
    return static_cast<uint32_t>(top - lowest + 1);
}
} // namespace

void sendLevelChunk(int sock, sockaddr_in clientAddr, ClientState& state, int32_t chunkX, int32_t chunkZ) {
    (void)sock; (void)clientAddr;
    DimensionScope scope(state.dimension);
    vector<uint8_t> packet;
    writeVarInt(packet, 58); // LevelChunk

    writeZigZag32(packet, chunkX);
    writeZigZag32(packet, chunkZ);
    writeZigZag32(packet, currentDimension());     // Dimension: 0 Overworld, 1 Nether
    const bool imported = importedWorldActive() || currentDimension() != kOverworld;
    vector<uint8_t> rawPayload;
    const uint32_t subChunks = imported ? buildImportedPayload(rawPayload, chunkX, chunkZ) : kInlineSubChunkCount;
    writeVarInt(packet, subChunks);                // sub-chunks carried in the payload
    writeBool(packet, false);                      // SubChunkLimit absent => INLINE mode
    writeBool(packet, false);                      // CacheEnabled -- no blob-cache transaction
    writeVarInt(packet, 0);                        // blob hash count (cache disabled)

    // Persistence: reuse this chunk's saved terrain if it is in the current
    // format AND nothing in it has been edited since -- otherwise (nothing
    // saved, a stale save from an older version, or a break/place recorded
    // in blockEdits() since it was last generated) regenerate it fresh and
    // save the new copy over the old one. Without the edits check, a
    // broken or placed block would only ever show up in the ONE
    // LevelChunk send that immediately followed it (see WorldEdits.h) --
    // any later resend of the same chunk (a second player joining, this
    // same player re-entering render distance) would revert to whatever
    // was cached, silently undoing the edit.
    bool loaded = imported || (tryLoadChunkRaw(chunkX, chunkZ, rawPayload) && isCurrentPayloadFormat(rawPayload)
                  && !chunkHasEdits(chunkX, chunkZ));
    if (!loaded) {
        rawPayload.clear();
        for (uint32_t i = 0; i < kInlineSubChunkCount; i++) {
            const int8_t yIndex = static_cast<int8_t>(kLowestSubChunkIndex + static_cast<int>(i));
            if (yIndex == kTerrainSubChunkIndex) appendTerrainSubChunk(rawPayload, yIndex, chunkX, chunkZ);
            else                                 appendEmptySubChunk(rawPayload, yIndex);
        }
        appendBiomeColumn(rawPayload);
        writeVarInt(rawPayload, 0); // Border blocks (Education Edition only) -- none
        appendBlockData(rawPayload, currentDimension(), chunkX, chunkZ); // placed chests, heads
        saveChunkRaw(chunkX, chunkZ, rawPayload);
    }

    writeVarInt(packet, static_cast<uint32_t>(rawPayload.size()));
    packet.insert(packet.end(), rawPayload.begin(), rawPayload.end());
    // NEW in protocol 2225 (1.26.60+): trailing "Is Client Biome Update" bool.
    // false = the client keeps its own biome data rather than being overridden.
    writeBool(packet, false);

    state.sentChunks.insert({chunkX, chunkZ}); // remembered for chunk streaming (Multiplayer.cpp)
    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent LevelChunk(" << chunkX << ", " << chunkZ << ") -- inline, "
         << subChunks << " sub-chunks + biomes (" << rawPayload.size() << " bytes payload)\n";
}
