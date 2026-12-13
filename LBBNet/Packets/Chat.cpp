#include "Chat.h"
#include "../Server/Commands.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "../../Config/Config.h"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <iostream>
#include <utility>

using namespace std;

namespace {

constexpr size_t kMaxChatBytes = 512;      // vanilla chat limit
constexpr int64_t kChatWindowMs = 3000;    // flood guard: at most kChatMaxInWindow
constexpr uint32_t kChatMaxInWindow = 6;   // messages per kChatWindowMs

int64_t nowMs() {
    return chrono::duration_cast<chrono::milliseconds>(
        chrono::steady_clock::now().time_since_epoch()).count();
}

// Removes control characters and Minecraft formatting codes (the section
// sign U+00A7, UTF-8 C2 A7) so players can't inject colours/formatting, then
// trims surrounding spaces and caps the length.
string sanitizeChat(const string& in) {
    string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == 0xC2 && i + 1 < in.size() && (unsigned char)in[i + 1] == 0xA7) { i++; continue; }
        if (c < 0x20 || c == 0x7F) continue;
        out.push_back((char)c);
    }
    size_t a = out.find_first_not_of(' ');
    if (a == string::npos) return "";
    size_t b = out.find_last_not_of(' ');
    out = out.substr(a, b - a + 1);
    if (out.size() > kMaxChatBytes) out.resize(kMaxChatBytes);
    return out;
}

struct OutMsg {
    string text;
    bool success;
    vector<string> params;
};

// CommandOutputPacket, protocol 2259 (docs: CommandOutputPacket). The two enum-like strings must use the
// documented spellings EXACTLY ("Player", "AllOutput") -- a lower-case "alloutput" is an invalid string and the
// client disconnects with PacketViolationWarning / "invalid string". 2259 also added a per-message optional
// Raw Message after Parameters.
void sendCommandOutput(int sock, sockaddr_in addr, ClientState& to,
                       const string& originStr, const uint8_t uuid[16],
                       const string& requestId, int64_t playerUniqueId,
                       const vector<OutMsg>& msgs, uint32_t successCount) {
    string origin = originStr;
    if (origin.empty() || origin == "player" || origin == "Player") origin = "Player";
    else if (origin == "devconsole" || origin == "dev_console") origin = "DevConsole";
    else if (origin == "test") origin = "Test";
    else if (origin == "automationplayer" || origin == "automation_player") origin = "AutomationPlayer";

    vector<uint8_t> p;
    writeVarInt(p, 79);                       // CommandOutput
    writeString(p, origin);                   // origin type (string enum)
    p.insert(p.end(), uuid, uuid + 16);       // origin UUID: MSB u64 + LSB u64, echoed as received
    writeString(p, requestId);                // request id
    writeInt64(p, playerUniqueId);            // player id
    writeString(p, "AllOutput");              // output type (string enum: None/LastOutput/Silent/AllOutput/DataSet)
    writeUInt(p, successCount);               // success count (fixed u32)
    writeVarInt(p, (uint32_t)msgs.size());    // output messages
    for (const auto& m : msgs) {
        writeString(p, m.text);               // message id (shown as-is when it is not a translation key)
        writeBool(p, m.success);
        writeVarInt(p, (uint32_t)m.params.size());
        for (const auto& s : m.params) writeString(p, s);
        writeBool(p, false);                  // Raw Message: absent (NEW in 2259)
    }
    writeBool(p, false);                      // Data Set: absent
    queueGamePacket(to, p);
    flushGamePackets(sock, addr, to);
}


} // namespace

void handleText(int sock, sockaddr_in clientAddr, ClientState& state,
                const vector<uint8_t>& data, size_t& offset) {
    (void)sock; (void)clientAddr;
    (void)readBool(data, offset);                 // needs translation
    (void)readUByte(data, offset);                // category
    uint8_t type = readUByte(data, offset);       // text type

    string message;
    switch (type) {
        case 1: case 7: case 8:                   // chat / whisper / announcement: source + message
            (void)readString(data, offset);       // client-supplied source name: never trusted
            message = readString(data, offset);
            break;
        case 0: case 5: case 6: case 9: case 10: case 11: // message only
            message = readString(data, offset);
            break;
        case 2: case 3: case 4: {                 // message + parameters
            message = readString(data, offset);
            uint32_t n = readVarInt(data, offset);
            if (n > 4) throw out_of_range("too many text parameters");
            for (uint32_t i = 0; i < n; i++) (void)readString(data, offset);
            break;
        }
        default:
            return;
    }
    if (type != 1 || !state.spawned) return;      // only ordinary chat from spawned players

    message = sanitizeChat(message);
    if (message.empty()) return;

    int64_t now = nowMs();
    if (now - state.chatWindowStartMs > kChatWindowMs) {
        state.chatWindowStartMs = now;
        state.chatWindowCount = 0;
    }
    if (++state.chatWindowCount > kChatMaxInWindow) {
        cout << "[Chat] Dropped message from " << state.displayName << " (rate limit)\n";
        return;
    }

    // Broadcast with the AUTHENTICATED display name (anti-spoofing).
    vector<uint8_t> p;
    writeVarInt(p, 9);                 // Text
    writeBool(p, false);               // needs translation
    writeUByte(p, 1);                  // category: authored message
    writeUByte(p, 1);                  // type: chat
    writeString(p, state.displayName); // source name
    writeString(p, message);           // message
    writeString(p, state.xuid);        // xuid
    writeString(p, "");                // platform chat id
    writeBool(p, false);               // no filtered message
    forEachClient([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, p);
        flushGamePackets(serverSocket, c.addr, c);
    });
    cout << "[Chat] <" << state.displayName << "> " << message << "\n";
}

void handleCommandRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                          const vector<uint8_t>& data, size_t& offset) {
    string line      = readString(data, offset);
    string originStr = readString(data, offset);
    uint8_t uuid[16];
    for (int i = 0; i < 16; i++) uuid[i] = readUByte(data, offset);
    string requestId = readString(data, offset);
    int64_t playerUid = readInt64(data, offset);
    (void)readBool(data, offset);                 // internal
    (void)readString(data, offset);               // version
    if (!state.spawned) return;

    cout << "[Command] " << state.displayName << " ran: " << line << "\n";

    // The command engine (Commands.cpp) checks permissions, resolves @a/@s/@e/@p/@r and
    // player names, and does the actual work. A command the player may not use gets the
    // same "unknown command" reply as in vanilla.
    CmdSender sender;
    sender.player = &state;
    CmdResult result = runCommand(sender, line);

    vector<OutMsg> out;
    for (const CmdMessage& m : result.messages) out.push_back({m.text, m.success, m.params});
    uint32_t ok = result.successCount;
    sendCommandOutput(sock, clientAddr, state, originStr, uuid, requestId, playerUid, out, ok);
}
