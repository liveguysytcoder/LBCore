#include "BrewingUI.h"
#include "Crafting.h"
#include "FurnaceUI.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/InventoryContentPacket.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/ReachCheck.h"
#include "../World/Dimension.h"
#include "../World/WorldEdits.h"
#include "../../LBNet/Server/Server.h"
#include <iostream>

using namespace std;

namespace brewing {

namespace {

void (*g_saveHook)(const ClientState&) = nullptr;
constexpr uint8_t kScreenType = 4;          // ContainerType::BrewingStand
// ContainerSetData keys
constexpr int kDataBrewTime = 0, kDataFuelAmount = 1, kDataFuelTotal = 2;

bool looksAt(const ClientState& c, int dim, int32_t x, int32_t y, int32_t z) {
    const ClientState::BrewingWindow& w = c.brewWin;
    return w.open && w.dim == dim && w.x == x && w.y == y && w.z == z;
}

void sendData(ClientState& v, int key, int value) {
    vector<uint8_t> p;
    writeVarInt(p, 51);                    // ContainerSetData
    writeUByte(p, kWindowId);
    writeZigZag32(p, key);
    writeZigZag32(p, value);
    queueGamePacket(v, p);
}

void sendProgress(ClientState& v, const State& s) {
    sendData(v, kDataBrewTime, s.brewTime);
    sendData(v, kDataFuelAmount, s.fuel);
    sendData(v, kDataFuelTotal, s.fuelTotal);
}

void sendContents(ClientState& v, const State& s) {
    vector<uint8_t> p;
    writeVarInt(p, 49);                    // InventoryContent
    writeVarInt(p, kWindowId);
    writeVarInt(p, kSlots);
    for (const Slot& it : s.slot) {
        if (it.count > 0) writeStackDescriptor(p, it);
        else writeEmptyStackDescriptor(p);
    }
    writeUByte(p, 0);                      // FullContainerName: none (as FurnaceUI)
    writeBool(p, false);
    writeEmptyStackDescriptor(p);          // storage item
    queueGamePacket(v, p);
}

}  // namespace

void setPlayerSaveHook(void (*hook)(const ClientState&)) { g_saveHook = hook; }

bool isBrewingContainer(uint8_t c) { return c == kContainerIngredient || c == kContainerBottles || c == kContainerFuel; }

int indexFor(uint8_t c, uint8_t slotNum) {
    if (c == kContainerIngredient) return kIngredient;
    if (c == kContainerFuel) return kFuel;
    if (c == kContainerBottles && slotNum >= kFirstBottle && slotNum <= kLastBottle) return slotNum;
    return -1;
}

bool open(int sock, sockaddr_in addr, ClientState& s, int32_t x, int32_t y, int32_t z) {
    if (!s.spawned || s.vit.dead || !withinReach(s, x, y, z)) {
        cout << "[Brewing] open refused for " << s.displayName << " (not spawned, dead or out of reach)\n";
        return false;
    }
    State* st = stateAt(s.dimension, x, y, z);
    if (!st) { cout << "[Brewing] open refused: no brewing stand at (" << x << ", " << y << ", " << z << ")\n"; return false; }
    if (s.brewWin.open) closeFor(s);
    furnace::closeFor(s);
    crafting::returnItems(s, true);

    s.brewWin.open = true;
    s.brewWin.dim = s.dimension;
    s.brewWin.x = x; s.brewWin.y = y; s.brewWin.z = z;

    vector<uint8_t> p;
    writeVarInt(p, 46);                    // ContainerOpen
    writeUByte(p, kWindowId);
    writeUByte(p, kScreenType);
    writeZigZag32(p, x);
    writeVarInt(p, uint32_t(y));
    writeZigZag32(p, z);
    writeZigZag64(p, -1);
    queueGamePacket(s, p);
    sendContents(s, *st);
    sendProgress(s, *st);
    flushGamePackets(sock, addr, s);
    return true;
}

void onClientClosed(ClientState& s) { s.brewWin.open = false; }

void closeFor(ClientState& s) {
    if (!s.brewWin.open) return;
    s.brewWin.open = false;
    vector<uint8_t> p;
    writeVarInt(p, 47);                    // ContainerClose
    writeUByte(p, kWindowId);
    writeUByte(p, kScreenType);
    writeBool(p, true);
    queueGamePacket(s, p);
    flushGamePackets(serverSocket, s.addr, s);
    crafting::returnItems(s, true);        // whatever was on the cursor
}

bool stillUsable(ClientState& s) {
    if (!s.brewWin.open) return true;
    const ClientState::BrewingWindow& w = s.brewWin;
    bool ok = s.spawned && !s.vit.dead && s.dimension == w.dim && withinReach(s, w.x, w.y, w.z) && existing(w.dim, w.x, w.y, w.z);
    if (ok) { DimensionScope scope(w.dim); ok = isStandBlock(trueBlockAt(w.x, w.y, w.z)); }
    if (!ok) closeFor(s);
    return ok;
}

State* openState(ClientState& s) {
    return s.brewWin.open ? existing(s.brewWin.dim, s.brewWin.x, s.brewWin.y, s.brewWin.z) : nullptr;
}

Slot* slotFor(ClientState& s, uint8_t containerId, uint8_t slotNum) {
    State* st = openState(s);
    const int idx = indexFor(containerId, slotNum);
    return st && idx >= 0 ? &st->slot[idx] : nullptr;
}

void syncViewers(int dim, int32_t x, int32_t y, int32_t z, const State& st, unsigned changedSlots, bool progress) {
    forEachClient([&](ClientState& v) {
        if (!looksAt(v, dim, x, y, z)) return;
        for (int i = 0; i < kSlots; i++)
            if (changedSlots & (1u << i)) sendInventorySlot(serverSocket, v.addr, v, kWindowId, uint32_t(i), st.slot[i]);
        if (progress) { sendProgress(v, st); flushGamePackets(serverSocket, v.addr, v); }
    });
}

void afterPlayerChange(ClientState& s) {
    State* st = openState(s);
    if (!st) return;
    const ClientState::BrewingWindow w = s.brewWin;
    touch(w.dim, w.x, w.y, w.z);
    forEachClient([&](ClientState& v) {
        if (&v == &s || !looksAt(v, w.dim, w.x, w.y, w.z)) return;
        for (int i = 0; i < kSlots; i++) sendInventorySlot(serverSocket, v.addr, v, kWindowId, uint32_t(i), st->slot[i]);
    });
    saveAll();
    if (g_saveHook) g_saveHook(s);
}

void closeViewersAt(int dim, int32_t x, int32_t y, int32_t z) {
    forEachClient([&](ClientState& v) { if (looksAt(v, dim, x, y, z)) closeFor(v); });
}

void tickViewers() {
    forEachClient([](ClientState& v) { if (v.brewWin.open) stillUsable(v); });
}

}  // namespace brewing
