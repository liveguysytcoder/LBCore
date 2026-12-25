#pragma once
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

using namespace std;

// Event IDs sent with sendLevelEvent (Weather.cpp). The stop pair matches
// the real capture's post-spawn pair (packets #23/#24, both at (0,0,0)
// with data=0, since weather effects don't use their coordinates). Values
// confirmed against multiple independent PocketMine-derived sources.
enum class LevelEventType : int32_t {
    StartRain = 3001,      // data: strength (0..65535)
    StartThunder = 3002,
    StopRain = 3003,
    StopThunder = 3004,
};

// Sends LevelEvent (25 / 0x19) — one of the oldest, most stable packets in
// the protocol (world/particle/sound events). Fields: event (ZigZag
// VarInt32), position (3x float32 LE), data (ZigZag VarInt32).
void sendLevelEvent(int sock, sockaddr_in clientAddr, ClientState& state,
                     LevelEventType event, float x, float y, float z, int32_t data);
