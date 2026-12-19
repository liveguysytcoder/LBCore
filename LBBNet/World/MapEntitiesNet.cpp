// The server side of MapEntities: who sees which entity. Kept apart from MapEntities.cpp so that the
// parser and packet writers can be tested without the networking code.
#include "MapEntities.h"
#include "../Packets/GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "../../Config/Config.h"
#include <chrono>
#include <iostream>
#include <map>
#include <set>

using namespace std;

static map<int64_t, set<size_t>> g_shown;      // player entity id -> entities that player has been sent

void forgetMapEntityViewer(int64_t playerEntityId) { g_shown.erase(playerEntityId); }

void tickMapEntities() {
    using Clock = chrono::steady_clock;
    static Clock::time_point last;

    if (!getConfig().mapEntities || mapEntities().empty()) return;
    const auto now = Clock::now();
    if (now - last < chrono::milliseconds(250)) return;
    last = now;

    const auto& all = mapEntities();
    set<int64_t> present;
    forEachClient([&](ClientState& c) {
        if (!c.spawned || c.entityId == 0) { g_shown.erase(c.entityId); return; }   // a fresh connection starts empty
        present.insert(c.entityId);
        set<size_t> wanted;
        for (const auto& chunk : c.sentChunks)
            if (const vector<size_t>* ids = mapEntitiesInChunk(chunk.first, chunk.second, c.dimension)) wanted.insert(ids->begin(), ids->end());
        set<size_t>& have = g_shown[c.entityId];
        if (wanted == have) return;
        for (size_t i : wanted)
            if (!have.count(i))
                for (const auto& pk : mapEntityAddPackets(all[i])) queueGamePacket(c, pk);
        for (size_t i : have)
            if (!wanted.count(i)) queueGamePacket(c, mapEntityRemovePacket(all[i]));
        have = std::move(wanted);
        flushGamePackets(serverSocket, c.addr, c);
    });
    for (auto it = g_shown.begin(); it != g_shown.end();) it = present.count(it->first) ? next(it) : g_shown.erase(it);
}
