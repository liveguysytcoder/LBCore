#include "BlockBreakEffects.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "../World/WorldEdits.h"
#include "../Server/ToolRules.h"
#include "../Server/Effects.h"
#include <cmath>
#include <algorithm>
#include <cmath>

namespace {
// LevelEvent ids. 3600-3602 and 2001 are the long-standing values; 3603-3608 are the per-face ParticlesCrackBlock
// events added in protocol 582 (Down, Up, North, South, West, East) -- see the Mojang protocol docs changelog.
constexpr int32_t kEvParticlesDestroyBlock = 2001;
constexpr int32_t kEvStartBlockCracking    = 3600;
constexpr int32_t kEvStopBlockCracking     = 3601;
constexpr int32_t kEvUpdateBlockCracking   = 3602;
constexpr int32_t kEvParticlesCrackBlock0  = 3603;   // + face (0 down, 1 up, 2 north, 3 south, 4 west, 5 east)

void broadcastLevelEvent(int32_t ev, float x, float y, float z, int32_t data) {
    vector<uint8_t> packet;
    writeVarInt(packet, 25);            // LevelEvent
    writeZigZag32(packet, ev);
    writeFloat(packet, x); writeFloat(packet, y); writeFloat(packet, z);
    writeZigZag32(packet, data);
    forEachViewer([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

}  // namespace

int32_t estimateBreakTicks(const string& blockName, const string& heldItem, int efficiency) {
    return toolrules::breakTicks(blockName, heldItem, efficiency);
}

static int32_t crackRate(const string& block, ClientState& s) {
    const uint8_t sel = s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0;
    const ClientState::ItemStackSlot& held = s.mainInventory[sel];
    const string item = held.count ? held.name : string();
    float ticks = float(estimateBreakTicks(block, item, toolrules::enchantLevel(held, toolrules::kEfficiency)));
    ticks /= 1.0f + 0.2f * float(effects::level(s, effects::Haste));
    ticks /= std::pow(0.3f, float(std::min(effects::level(s, effects::MiningFatigue), 4)));
    return 65535 / std::max<int32_t>(1, int32_t(std::min(ticks, 65535.0f)));
}

void blockBreakStartEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z) {
    const string block = trueBlockAt(x, y, z);
    broadcastLevelEvent(kEvStartBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, crackRate(block, breaker));
}

void blockBreakContinueEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z, int32_t face) {
    const string block = trueBlockAt(x, y, z);
    const int32_t f = (face >= 0 && face <= 5) ? face : 1;
    broadcastLevelEvent(kEvParticlesCrackBlock0 + f, x + 0.5f, y + 0.5f, z + 0.5f, trueBlockHashAt(x, y, z));
    broadcastLevelEvent(kEvUpdateBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, crackRate(block, breaker));
}

void blockBreakStopEffects(int32_t x, int32_t y, int32_t z) {
    broadcastLevelEvent(kEvStopBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, 0);
}

void blockBreakDestroyEffects(int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    broadcastLevelEvent(kEvParticlesDestroyBlock, x + 0.5f, y + 0.5f, z + 0.5f, blockHash);
}
