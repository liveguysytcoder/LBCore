#include "Clients.h"
#include "../../LBBNet/Packets/Encryption.h"
#include <iostream>

using namespace std;

// Assigns numeric client indices in the order clients first connect.
uint16_t nextClientIndex = 0;

// Full per-connection state, keyed by "ip:connId" (see getClientKey()).
map<string, ClientState> clientStates;

void (*g_onClientRemoved)(ClientState&) = nullptr;
std::atomic<int> g_clientCount{0};

void forEachClient(const function<void(ClientState&)>& fn) {
    for (auto& kv : clientStates) fn(kv.second);
}

string getClientKey(sockaddr_in clientAddr) {
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &clientAddr.sin_addr, ip, sizeof(ip));
    return string(ip) + ":" + to_string(ntohs(clientAddr.sin_port));
}

ClientState& getOrCreateClient(sockaddr_in clientAddr) {
    string key = getClientKey(clientAddr);
    auto it = clientStates.find(key);
    if (it != clientStates.end()) {
        return it->second;
    }

    ClientState state;
    state.index = nextClientIndex++;
    state.addr = clientAddr;
    state.entityId = 2 + state.index; // id other clients see (own view is always 1)
    auto result = clientStates.emplace(key, state);
    g_clientCount = (int)clientStates.size();
    cout << "[Clients] New client " << key << " assigned index " << state.index << "\n";
    return result.first->second;
}

uint16_t addClient(sockaddr_in clientAddr) {
    return getOrCreateClient(clientAddr).index;
}

void removeClient(sockaddr_in clientAddr) {
    string key = getClientKey(clientAddr);
    auto it = clientStates.find(key);
    if (it != clientStates.end()) {
        if (g_onClientRemoved && it->second.spawned) g_onClientRemoved(it->second);
        destroyClientEncryption(it->second); // frees sendCipherCtx/recvCipherCtx if set
        clientStates.erase(it);
        g_clientCount = (int)clientStates.size();
    }
}

bool isClientConnected(sockaddr_in clientAddr) {
    return clientStates.count(getClientKey(clientAddr)) > 0;
}

// Non-creating lookup: returns nullptr if this address has no established
// session, instead of silently creating one. Used for any packet type that
// should only ever apply to an already-connected client (incoming data
// messages) so a late message from a connection that already closed
// doesn't spawn a new phantom client.
ClientState* findExistingClient(sockaddr_in clientAddr) {
    auto it = clientStates.find(getClientKey(clientAddr));
    if (it == clientStates.end()) return nullptr;
    return &it->second;
}
