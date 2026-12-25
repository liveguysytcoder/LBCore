#include "SetEntityDataPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include <iostream>

using namespace std;

void sendSetEntityData(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    vector<uint8_t> packet;
    writeVarInt(packet, 39); // SetActorData/SetEntityData (0x27) -- per
                              // PocketMine-MP's current ProtocolInfo.php.

    writeVarInt64(packet, 1); // Runtime Entity ID -- this project's one fixed player id

    // MOVEMENT FIX: an empty metadata list leaves the client's own player
    // without AffectedByGravity / HasCollision, which is exactly the
    // "floating / sliding, can't jump" symptom. Dragonfly always sends these.
    // ActorFlags bit positions. HAS_COLLISION / HAS_GRAVITY verified against the
    // Mojang docs changelog (protocol 560 added CAN_DASH(46) and displaced them
    // up by one: LINGERING 47, HAS_COLLISION 48, HAS_GRAVITY 49; nothing below
    // index 100 has moved since). 1 Sneaking, 3 Sprinting, 19 CanClimb,
    // 35 Breathing are the long-stable low bits (below 46, unaffected).
    int64_t flags = 0;
    flags |= (1LL << 19);   // CanClimb
    flags |= (1LL << 35);   // Breathing
    flags |= (1LL << 48);   // HAS_COLLISION
    flags |= (1LL << 49);   // HAS_GRAVITY
    if (state.isSneaking)  flags |= (1LL << 1);
    for (const auto& e : state.effects) if (e.id == 14) flags |= (1LL << 5);   // invisibility
    if (state.isSprinting) flags |= (1LL << 3);
    if (state.vit.fireTicks > 0) flags |= (1LL << 0);   // OnFire

    writeVarInt(packet, 2);          // Metadata: array count = 2 (flags, air supply)
    writeVarInt(packet, 0);          //   key  = 0 (EntityDataKeyFlags)
    writeVarInt(packet, 7);          //   variant index (control value) = 7 (int64)
    writeUByte(packet, 7);           //   payload "Type" field (uint8 enum, protocol 2168+) = 7 (int64)
    // Why twice: in the Mojang docs every DataItem payload struct carries its own
    // "Type" (uint8) field in addition to the variant discriminator. Writing it once
    // made the client read the first byte of the value (0x80) as the Type ->
    // "invalid enum value".
    writeZigZag64(packet, flags);    //   value (zigzag varint64)
    writeVarInt(packet, 7);          //   key  = 7 (AirSupply): the bubbles above the hunger bar
    writeVarInt(packet, 1);          //   variant index = 1 (int16)
    writeUByte(packet, 1);           //   payload "Type" field = 1 (int16), as above
    writeShort(packet, (int16_t)state.vit.airSupply);
    writeVarInt(packet, 0);   // PropertiesInt: array count = 0
    writeVarInt(packet, 0);   // PropertiesFloat: array count = 0
    writeVarInt64(packet, 0); // Tick

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent SetEntityData (flags, air " << state.vit.airSupply << ")\n";
}
