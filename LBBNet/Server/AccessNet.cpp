#include "AccessNet.h"
#include "Access.h"
#include "PlayerData.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/DisconnectPacket.h"
#include "../Packets/GamePacketSender.h"
#include "../../Config/Config.h"
#include "../../LBNet/NetherNet/NetherNetServer.h"
#include "../../LBNet/Server/Server.h"
#include <chrono>
#include <iostream>
#include <vector>

using namespace std;

namespace {
struct Pending { sockaddr_in addr; chrono::steady_clock::time_point due; };
vector<Pending> g_pending;
}

int playersOnline(const ClientState* except) {
    int n = 0;
    forEachClient([&](ClientState& c) { if (&c != except && c.loggedIn && !c.kicked) n++; });
    return n;
}

void kickClient(ClientState& s, const string& message, int32_t reason) {
    if (s.kicked) return;
    cout << "[Access] " << (s.displayName.empty() ? string("a connection") : s.displayName) << " was disconnected: " << message << "\n";
    savePlayerData(s);                        // keeps position / inventory (does nothing before the login finished)
    sendDisconnect(serverSocket, s.addr, s, reason, message, false);
    s.kicked = true;
    s.loggedIn = false;                       // the slot is free from now on
    g_pending.push_back({s.addr, chrono::steady_clock::now() + chrono::seconds(1)});
}

void tickKicks() {
    if (g_pending.empty()) return;
    const auto now = chrono::steady_clock::now();
    for (size_t i = 0; i < g_pending.size();) {
        if (g_pending[i].due > now) { i++; continue; }
        const sockaddr_in addr = g_pending[i].addr;
        g_pending.erase(g_pending.begin() + long(i));
        // The same steps as a connection that closed by itself (Server.cpp, NetEvent::Close).
        if (findExistingClient(addr)) removeClient(addr);
        nethernet::nethernetClose(nethernet::addrToConnId(addr));
    }
}

bool admitPlayer(int sock, sockaddr_in clientAddr, ClientState& s) {
    (void)sock; (void)clientAddr;
    const joinrules::Verdict v = joinrules::checkLogin(s.displayName, s.xuid, s.isOperator, playersOnline(&s));
    if (v.allowed) return true;
    cout << "[Access] refused " << s.displayName << " (" << s.xuid << "): " << v.message << "\n";
    kickClient(s, v.message, v.serverFull ? 25 : 55);
    return false;
}

void sendServerMessage(ClientState& s) {
    const string text = joinrules::formatServerMessage(getConfig().serverMessage, s.displayName, playersOnline(nullptr), getConfig().maxPlayers);
    if (joinrules::cleanText(text, 8).empty()) return;
    size_t from = 0;
    while (from <= text.size()) {               // one chat line per line of the message
        size_t nl = text.find('\n', from);
        const string line = text.substr(from, nl == string::npos ? string::npos : nl - from);
        if (!line.empty()) {
            vector<uint8_t> p;
            writeVarInt(p, 9);       // Text
            writeBool(p, false);     // needs translation
            writeUByte(p, 0);        // category: message only
            writeUByte(p, 0);        // type: raw
            writeString(p, joinrules::cleanText(line, 400));
            writeString(p, "");      // xuid
            writeString(p, "");      // platform chat id
            writeBool(p, false);     // no filtered message
            queueGamePacket(s, p);
        }
        if (nl == string::npos) break;
        from = nl + 1;
    }
    flushGamePackets(serverSocket, s.addr, s);
}
