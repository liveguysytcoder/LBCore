#include "UpdateAbilitiesPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "GameMode.h"
#include "../Server/Permissions.h"
#include "../Server/Protection.h"
#include <iostream>

using namespace std;

void sendUpdateAbilities(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    vector<uint8_t> packet;
    writeVarInt(packet, 187); // UpdateAbilities (0xBB) -- per PocketMine-MP's
                               // current ProtocolInfo.php.

    // FIXED (confirmed against real protocol.json for 1.26.40): entity_unique_id
    // is a raw little-endian signed 64-bit int (li64), NOT a zigzag varint.
    // Using writeZigZag64 here desynced every byte that followed it in the
    // packet -- this was the real root cause behind the downstream li32/lf32
    // read failures, not AbilityLayers itself.
    writeInt64(packet, 1);    // entity_unique_id: li64
    // permission_level: 0 visitor, 1 member, 2 operator. command_permission: 0 normal,
    // 1 game directors (what operators get). Both come from /op, /deop and permissions.json.
    writeUByte(packet, perm::wirePermissionLevel(state));
    writeUByte(packet, perm::wireCommandPermission(state));

    writeUByte(packet, 1);       // abilities: array count = 1
    // FIXED: layer type is a lu16 mapper where 0 = "cache" and 1 = "base" --
    // we want "base", so this must be 1, not 0.
    writeUShort(packet, 1);      // AbilityLayers.type = base (1)
    // CONFIRMED against Dragonfly's real SendAbilities (server/session/player.go):
    // "allowed" (real field name: Abilities) is a FIXED mask, always
    // protocol.AbilityCount-1 = 0xFFFFF regardless of game mode.
    writeUInt(packet, gm::allowedAbilities(state.gameMode, state.isOperator)); // allowed: AbilitySet (lu32 bitflags) -- depends on THIS player's gamemode
                                  // mask, fine to leave as "capable of all 20".
    // FIXED: "enabled" is the actual current boolean state of each ability,
    // not a second capability mask -- it was also 0xFFFFF, which includes
    // bit 15 (1<<15 = 0x8000), AbilityMuted (confirmed against gophertunnel's
    // minecraft/protocol/ability.go). Setting that bit true tells the client
    // this player IS muted, which is exactly the "Chat is currently
    // disabled" message the client showed locally, before the message ever
    // reached the server's own (correctly implemented) Chat.cpp. Clearing
    // just that one bit here (0xFFFFF & ~0x8000 = 0xF7FFF) is the fix.
    // FIXED (regression): this was 0xFFFFF & ~0x8000, which sets EVERY
    // ability bit except Muted to "on" -- including Flying and NoClip,
    // which are NOT true for a normal (not currently flying) creative
    // player. A client told Flying=true when it isn't flying will apply
    // flight physics instead of ground physics, breaking normal walking
    // and jumping. Computed directly from Dragonfly's real SendAbilities()
    // logic for creative, non-flying: MayFly, Invulnerable, InstantBuild,
    // Build, Mine, DoorsAndSwitches, OpenContainers, AttackPlayers,
    // AttackMobs = 0xD3F. Flying and NoClip are correctly OFF here.
    writeUInt(packet, protect::enabledAbilities(state)); // enabled: AbilitySet -- creative == 0xD3F, operators add OperatorCommands|Teleport; lobby protection takes Build/Mine/AttackMobs from visitors
    writeFloat(packet, 0.05f);   // fly_speed: lf32 (vanilla default)
    // FIXED: vertical_fly_speed (lf32) was missing entirely -- the real
    // schema has it between fly_speed and walk_speed, so the packet was one
    // float short and everything from walk_speed onward was being misread.
    writeFloat(packet, 1.0f);    // vertical_fly_speed: lf32 (vanilla/Dragonfly default is 1.0; 0.05 made flying up crawl)
    writeFloat(packet, 0.1f);    // walk_speed: lf32 (vanilla default)

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent UpdateAbilities (" << gm::name(state.gameMode) << (state.isOperator ? ", operator" : "") << ")\n";
}
