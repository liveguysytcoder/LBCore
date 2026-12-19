#include "BlockSounds.h"
#include "../../Config/Config.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
bool g_namedSoundsEnabled = true;

bool has(const string& s, const char* part) { return s.find(part) != string::npos; }

// Block name -> Bedrock sound group name. Bedrock's sounds.json maps break/place of a material to "dig.<material>".
const char* materialSound(const string& full) {
    const string n = full.rfind("minecraft:", 0) == 0 ? full.substr(10) : full;
    if (has(n, "sandstone")) return "dig.stone";
    if (has(n, "glass") || has(n, "ice") || has(n, "sea_lantern")) return "dig.glass";
    if (has(n, "wool") || has(n, "carpet") || has(n, "_bed") || n == "bed" || has(n, "moss")) return "dig.cloth";
    if (has(n, "snow")) return "dig.snow";
    if (n == "sand" || has(n, "red_sand")) return "dig.sand";
    if (has(n, "gravel") || has(n, "dirt") || has(n, "soul_sand") || has(n, "soul_soil") || has(n, "clay") ||
        has(n, "mud") || has(n, "farmland") || has(n, "podzol") || has(n, "mycelium")) return "dig.gravel";
    if (has(n, "grass") || has(n, "leaves") || has(n, "vine") || has(n, "sapling") || has(n, "flower") ||
        has(n, "fern") || has(n, "azalea") || has(n, "hay_block")) return "dig.grass";
    if (has(n, "planks") || has(n, "log") || has(n, "wood") || has(n, "fence") || has(n, "door") || has(n, "stem") ||
        has(n, "bookshelf") || has(n, "crafting_table") || has(n, "chest") || has(n, "barrel") || has(n, "ladder") ||
        has(n, "sign") || has(n, "bamboo") || (has(n, "slab") && has(n, "wooden"))) return "dig.wood";
    return "dig.stone";
}

// PlaySound (86). Layout taken from Mojang's PlaySoundPacket page (protocol 2259 / 1.26.70):
//   0 Name                         string
//   1 Position                     BlockPos, in 1/8 block units: X, Y and Z are ALL signed (zigzag) varint32
//   2 Volume                       float
//   3 Pitch                        float
//   4 Loop Count                   varint32 (zigzag)
//   5 Bypass Listener Range Check  bool
//   6 Server Sound Handle          optional  = bool present [+ uint64]
//   7 Playback Position Seconds    optional  = bool present [+ float]
//   8 Start Delay Seconds          optional  = bool present [+ float]          <- added in 1.26.70 (protocol 2250+)
//   9 Attach Options               optional  = bool present [+ varuint64 actor runtime id]   <- added in 1.26.70
// Every "optional" costs one presence byte even when absent. This function has now been wrong twice by stopping a field
// or two short; the client's PacketViolationWarning ("read() overflow checkedNumber = N+1, mReadPointer = N") always means
// "I wanted one more byte". Fields 8 and 9 are only written for protocol >= 2259; older clients (2225) stop after field 7.
// Y used to be written as an UNSIGNED varint, which a signed reader decodes as half the value (sound played at the wrong height).
void sendPlaySound(ClientState& c, const string& name, float x, float y, float z, float volume, float pitch) {
    vector<uint8_t> p;
    writeVarInt(p, 86);
    writeString(p, name);
    writeZigZag32(p, (int32_t)std::lround(x * 8.0f));
    writeZigZag32(p, (int32_t)std::lround(y * 8.0f));
    writeZigZag32(p, (int32_t)std::lround(z * 8.0f));
    writeFloat(p, volume);
    writeFloat(p, pitch);
    writeZigZag32(p, 0);     // 4 Loop Count: play once
    writeBool(p, false);     // 5 Bypass Listener Range Check
    writeBool(p, false);     // 6 Server Sound Handle: not present
    writeBool(p, false);     // 7 Playback Position Seconds: not present
    if (getConfig().protocolVersion >= 2259) {
        writeBool(p, false); // 8 Start Delay Seconds: not present (plays when ready)
        writeBool(p, false); // 9 Attach Options: not present (plays at the position, not attached to an actor)
    }
    queueGamePacket(c, p);
    flushGamePackets(serverSocket, c.addr, c);
}

void broadcastSound(const string& name, float x, float y, float z, float volume, float pitch) {
    if (!g_namedSoundsEnabled) return;
    forEachViewer([&](ClientState& c) {
        if (!c.spawned) return;
        sendPlaySound(c, name, x, y, z, volume, pitch);
    });
}
}  // namespace

void playBlockPlaceSound(int32_t x, int32_t y, int32_t z, const string& blockName) {
    broadcastSound(materialSound(blockName), x + 0.5f, y + 0.5f, z + 0.5f, 1.0f, 0.8f);
}

void playBlockBreakSound(int32_t x, int32_t y, int32_t z, const string& blockName) {
    broadcastSound(materialSound(blockName), x + 0.5f, y + 0.5f, z + 0.5f, 1.0f, 0.8f);
}

void playSoundAt(const string& name, float x, float y, float z, float volume, float pitch) {
    broadcastSound(name, x, y, z, volume, pitch);
}

void playNamedSoundToAll(const string& name, float volume, float pitch) {
    if (!g_namedSoundsEnabled) { std::cout << "[Sound] named sounds are disabled (a client rejected the packet)\n"; return; }
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        sendPlaySound(c, name, c.posX, c.posY - 1.62f, c.posZ, volume, pitch);
    });
    std::cout << "[Sound] played \"" << name << "\" (volume " << volume << ", pitch " << pitch << ") at every player\n";
}

void handleNamedSoundViolation() {
    if (!g_namedSoundsEnabled) return;
    g_namedSoundsEnabled = false;
    std::cout << "[Sound] Client rejected PlaySound (86): named sounds are now DISABLED until restart\n";
}
