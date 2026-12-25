#include "AvailableCommandsPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "ItemLookup.h"
#include "../Server/Commands.h"
#include "../../Config/Config.h"
#include <iostream>
#include <string>
#include <vector>

using namespace std;

// AvailableCommands (id 76), built PER PLAYER: a member only gets the commands a
// member may run; an operator also gets /gamemode /give /op /deop.
//
// Layout (EIGHT slices, each with a varuint count), as used by this server since 26.51:
//   enumValues, chainedSubcommandValues, suffixes, enums, chainedSubcommands,
//   commands, softEnums, constraints
// Command entry: name, description, flags(u16), permission(string), aliasesOffset(u32,
// 0xFFFFFFFF = none), chainedSubcommandOffsets(slice), overloads(slice of
// {chaining bool, parameters slice}).
// Parameter: name, type(u32 LE), optional(bool), options(u8).
//
// Parameter type (u32): ARG_FLAG_VALID | basic type id, or an enum reference.
// Basic type ids for this protocol generation (checked against Mojang-derived
// tables for 1.26.50+; NOT the older numbering where String was 48):
//   Int = 1, Value = 4, Target = 8, String = 56
// Enum arguments use SOFT enums (name + string list sent in the softEnums slice):
// they give tab-completion but accept any text, and they avoid the variable
// enum-index width that hard enums need. The server validates the words itself.
//
// Every command sent here carries permission "any": the client is only ever shown
// commands this player may run, so the permission string does not have to do the
// filtering (and a wrong spelling of a higher level can't hide anything).
//
// With enable-commands=false in server.properties the original empty command list is
// sent instead.
namespace {
constexpr uint32_t kArgValid    = 0x100000;
constexpr uint32_t kArgSoftEnum = 0x4000000;
constexpr uint32_t kTypeInt     = 1;
constexpr uint32_t kTypeTarget  = 8;
constexpr uint32_t kTypeString  = 56;

struct SoftEnum { string name; vector<string> values; };
}  // namespace

void sendAvailableCommands(int sock, sockaddr_in clientAddr, ClientState& state) {
    (void)sock; (void)clientAddr;
    vector<uint8_t> packet;
    writeVarInt(packet, 76);

    if (!getConfig().enableCommands) {
        for (int i = 0; i < 9; i++) writeVarInt(packet, 0); // original empty packet, unchanged
        queueGamePacket(state, packet);
        cout << "[Bedrock] Sent empty AvailableCommands (enable-commands=false)\n";
        return;
    }

    // Commands this player may use.
    vector<const CmdDef*> cmds;
    bool usesMode = false, usesItem = false;
    for (const CmdDef& d : commandCatalogue()) {
        if (d.opOnly && !state.isOperator) continue;
        cmds.push_back(&d);
        for (const auto& ov : d.overloads)
            for (const CmdParam& p : ov) {
                if (p.type == ParamType::GameModeEnum) usesMode = true;
                if (p.type == ParamType::ItemEnum) usesItem = true;
            }
    }

    // Soft enums actually referenced, with their final indexes.
    vector<SoftEnum> soft;
    int modeIndex = -1, itemIndex = -1;
    if (usesMode) {
        modeIndex = (int)soft.size();
        soft.push_back({"GameMode", {"survival", "creative", "adventure", "spectator", "default", "s", "c", "a", "d"}});
    }
    if (usesItem) {
        itemIndex = (int)soft.size();
        SoftEnum items{"Item", {}};
        items.values.reserve(kRegisteredItemCount);
        for (size_t i = 0; i < kRegisteredItemCount; i++) {
            string n = kRegisteredItems[i].name;
            if (n == "minecraft:air") continue;
            items.values.push_back(n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n);
        }
        soft.push_back(std::move(items));
    }

    writeVarInt(packet, 0); // enum values
    writeVarInt(packet, 0); // chained subcommand values
    writeVarInt(packet, 0); // suffixes
    writeVarInt(packet, 0); // enums
    writeVarInt(packet, 0); // chained subcommands
    writeVarInt(packet, (uint32_t)cmds.size()); // commands
    for (const CmdDef* c : cmds) {
        writeString(packet, c->name);
        writeString(packet, c->description);
        writeUShort(packet, 0);            // flags
        writeString(packet, "any");        // permission level (see header comment)
        writeUInt(packet, 0xFFFFFFFFu);    // aliases offset: none
        writeVarInt(packet, 0);            // chained subcommand offsets
        writeVarInt(packet, (uint32_t)c->overloads.size());
        for (const auto& overload : c->overloads) {
            writeBool(packet, false);                       // chaining
            writeVarInt(packet, (uint32_t)overload.size()); // parameters
            for (const CmdParam& p : overload) {
                uint32_t type = 0;
                switch (p.type) {
                    case ParamType::Int:          type = kArgValid | kTypeInt; break;
                    case ParamType::Target:       type = kArgValid | kTypeTarget; break;
                    case ParamType::Text:         type = kArgValid | kTypeString; break;
                    case ParamType::GameModeEnum: type = kArgValid | kArgSoftEnum | (uint32_t)modeIndex; break;
                    case ParamType::ItemEnum:     type = kArgValid | kArgSoftEnum | (uint32_t)itemIndex; break;
                }
                writeString(packet, p.name);
                writeUInt(packet, type);
                writeBool(packet, p.optional);
                writeUByte(packet, 0);                      // options
            }
        }
    }
    writeVarInt(packet, (uint32_t)soft.size()); // soft enums
    for (const SoftEnum& e : soft) {
        writeString(packet, e.name);
        writeVarInt(packet, (uint32_t)e.values.size());
        for (const string& v : e.values) writeString(packet, v);
    }
    writeVarInt(packet, 0); // constraints

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent AvailableCommands (" << cmds.size() << " commands"
         << (state.isOperator ? ", operator" : "") << ")\n";
}
