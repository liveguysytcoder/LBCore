// The part of the lobby protection that talks to the player. Kept apart from Protection.cpp so the
// rules themselves can be tested without any networking code.
#include "Protection.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include <chrono>
#include <iostream>

using namespace std;

namespace protect {

namespace {

// Same Text layout the server's own chat broadcast uses (Chat.cpp, authored message): the layout that
// is known to work with real clients. The source name is what the client shows in front of the message.
void sendNotice(ClientState& s, const char* message) {
    vector<uint8_t> p;
    writeVarInt(p, 9);                              // Text
    writeBool(p, false);                            // needs translation
    writeUByte(p, 1);                               // category: authored message
    writeUByte(p, 1);                               // type: chat
    writeString(p, "Lobby");                        // source name
    writeString(p, string("\xC2\xA7") + "c" + message);   // message, in red
    writeString(p, "");                             // xuid
    writeString(p, "");                             // platform chat id
    writeBool(p, false);                            // no filtered message
    queueGamePacket(s, p);
    flushGamePackets(serverSocket, s.addr, s);
}

}  // namespace

bool guard(ClientState& s, Action a, const string& target) {
    if (allowed(s, a)) return true;
    const int64_t now = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now().time_since_epoch()).count();
    if (noticeDue(s, a, now ? now : 1)) {
        cout << "[Protection] refused " << s.displayName << ": " << actionName(a)
             << (target.empty() ? string() : " (" + target + ")") << "\n";
        try {
            if (s.spawned) sendNotice(s, denyMessage(a));
        } catch (const exception& e) {
            cout << "[Protection] could not send the notice to " << s.displayName << ": " << e.what() << "\n";
        }
    }
    return false;
}

}  // namespace protect
