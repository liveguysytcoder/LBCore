#include "Experience.h"
#include "../World/ExperienceOrbs.h"
#include "FurnaceUI.h"
#include "BrewingUI.h"
#include "Crafting.h"
#include "../Packets/DataTypeHelper.h"
#include "../Packets/GamePacketSender.h"
#include "../Packets/InventoryContentPacket.h"
#include "../Packets/ItemStackIO.h"
#include "../Packets/ReachCheck.h"
#include "../World/WorldEdits.h"
#include "../../LBNet/Server/Server.h"
#include <iostream>

using namespace std;

namespace furnace {

namespace {

void (*g_saveHook)(const ClientState&) = nullptr;

int indexFor(uint8_t containerId) {
    return containerId == kContainerIngredient ? kIngredient : containerId == kContainerFuel ? kFuel : containerId == kContainerResult ? kOutput : -1;
}

uint8_t screenType(smelting::Kind k) { return k == smelting::Kind::Furnace ? 2 : k == smelting::Kind::Blast ? 27 : 28; }

bool looksAt(const ClientState& c, int dim, int32_t x, int32_t y, int32_t z) {
    const ClientState::FurnaceWindow& w = c.furnaceWin;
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

void sendProgress(ClientState& v, const State& f) {
    sendData(v, 0, f.cookTime);            // arrow
    sendData(v, 1, f.burnTime);            // flame: what is left
    sendData(v, 2, f.burnDuration);        // flame: what the fuel gave
    flushGamePackets(serverSocket, v.addr, v);
}

void sendContents(ClientState& v, const State& f) {
    vector<uint8_t> p;
    writeVarInt(p, 49);                    // InventoryContent
    writeVarInt(p, kWindowId);
    writeVarInt(p, 3);
    for (const Slot& s : f.slot) {
        if (s.count > 0) writeStackDescriptor(p, s);
        else writeEmptyStackDescriptor(p);
    }
    writeUByte(p, 0);                      // FullContainerName: none (as for every other window, see InventoryContentPacket.cpp)
    writeBool(p, false);
    writeEmptyStackDescriptor(p);          // storage item
    queueGamePacket(v, p);
}

}  // namespace

void setPlayerSaveHook(void (*hook)(const ClientState&)) { g_saveHook = hook; }

bool isFurnaceContainer(uint8_t c) { return indexFor(c) >= 0; }

bool open(int sock, sockaddr_in addr, ClientState& s, int32_t x, int32_t y, int32_t z) {
    if (!s.spawned || s.vit.dead || !withinReach(s, x, y, z)) return false;
    State* f = stateAt(s.dimension, x, y, z);
    if (!f) return false;
    if (s.furnaceWin.open) closeFor(s);
    brewing::closeFor(s);
    crafting::returnItems(s, true);        // the crafting grid and the cursor go back to the inventory first

    s.furnaceWin.open = true;
    s.furnaceWin.dim = s.dimension;
    s.furnaceWin.x = x; s.furnaceWin.y = y; s.furnaceWin.z = z;

    vector<uint8_t> p;
    writeVarInt(p, 46);                    // ContainerOpen
    writeUByte(p, kWindowId);
    writeUByte(p, screenType(f->kind));
    writeZigZag32(p, x);
    writeVarInt(p, uint32_t(y));           // BlockPos Y is an unsigned varint
    writeZigZag32(p, z);
    writeZigZag64(p, -1);                  // no actor
    queueGamePacket(s, p);
    sendContents(s, *f);
    sendData(s, 0, f->cookTime);
    sendData(s, 1, f->burnTime);
    sendData(s, 2, f->burnDuration);
    flushGamePackets(sock, addr, s);
    return true;
}

void onClientClosed(ClientState& s) { s.furnaceWin.open = false; }

void closeFor(ClientState& s) {
    if (!s.furnaceWin.open) return;
    smelting::Kind kind = smelting::Kind::Furnace;
    if (State* f = existing(s.furnaceWin.dim, s.furnaceWin.x, s.furnaceWin.y, s.furnaceWin.z)) kind = f->kind;
    s.furnaceWin.open = false;
    vector<uint8_t> p;
    writeVarInt(p, 47);                    // ContainerClose
    writeUByte(p, kWindowId);
    writeUByte(p, screenType(kind));
    writeBool(p, true);                    // server initiated
    queueGamePacket(s, p);
    flushGamePackets(serverSocket, s.addr, s);
    crafting::returnItems(s, true);        // whatever was on the cursor
}

bool stillUsable(ClientState& s) {
    if (!s.furnaceWin.open) return true;
    const ClientState::FurnaceWindow& w = s.furnaceWin;
    bool ok = s.spawned && !s.vit.dead && s.dimension == w.dim && withinReach(s, w.x, w.y, w.z) && existing(w.dim, w.x, w.y, w.z);
    if (ok) { DimensionScope scope(w.dim); ok = isFurnaceBlock(trueBlockAt(w.x, w.y, w.z)); }
    if (!ok) closeFor(s);
    return ok;
}

Slot* slotFor(ClientState& s, uint8_t containerId, int* slotIndex) {
    const int idx = indexFor(containerId);
    if (idx < 0 || !s.furnaceWin.open) return nullptr;
    State* f = existing(s.furnaceWin.dim, s.furnaceWin.x, s.furnaceWin.y, s.furnaceWin.z);
    if (!f) return nullptr;
    if (slotIndex) *slotIndex = idx;
    return &f->slot[idx];
}

bool placeAllowed(uint8_t containerId, const Slot& item) {
    const int idx = indexFor(containerId);
    return idx >= 0 && mayPlace(idx, item);
}

void syncViewers(int dim, int32_t x, int32_t y, int32_t z, const State& f, unsigned changedSlots, bool progress) {
    forEachClient([&](ClientState& v) {
        if (!looksAt(v, dim, x, y, z)) return;
        for (int i = 0; i < 3; i++)
            if (changedSlots & (1u << i)) sendInventorySlot(serverSocket, v.addr, v, kWindowId, uint32_t(i), f.slot[i]);
        if (progress) sendProgress(v, f);
    });
}

void beforeRequest(ClientState& s) {
    if (!s.furnaceWin.open) return;
    const ClientState::FurnaceWindow w = s.furnaceWin;
    const State* f = existing(w.dim, w.x, w.y, w.z);
    s.furnaceWin.outBefore = f ? int(f->slot[2].count) : 0;
}

void afterPlayerChange(ClientState& s) {
    if (!s.furnaceWin.open) return;
    const ClientState::FurnaceWindow w = s.furnaceWin;
    State* f = existing(w.dim, w.x, w.y, w.z);
    if (!f) return;
    // Taking anything out of the result slot pays all the XP the furnace has stored (vanilla), as orbs at the player's feet.
    if (f->slot[2].count < w.outBefore && f->xp > 0.0f) {
        const int pts = experience::roundedPoints(f->xp);
        f->xp = 0.0f;
        if (pts > 0) { DimensionScope scope(s.dimension); orbs::spawn(s.dimension, s.posX, s.posY - 1.2f, s.posZ, pts); }
    }
    s.furnaceWin.outBefore = int(f->slot[2].count);
    touch(w.dim, w.x, w.y, w.z);
    forEachClient([&](ClientState& v) {
        if (&v == &s || !looksAt(v, w.dim, w.x, w.y, w.z)) return;
        for (int i = 0; i < 3; i++) sendInventorySlot(serverSocket, v.addr, v, kWindowId, uint32_t(i), f->slot[i]);
    });
    saveAll();                              // furnace first, then the player: the window for losing an item in a crash
    if (g_saveHook) g_saveHook(s);          // (or having it twice) is only the time between these two lines
}

void closeViewersAt(int dim, int32_t x, int32_t y, int32_t z) {
    forEachClient([&](ClientState& v) { if (looksAt(v, dim, x, y, z)) closeFor(v); });
}

void tickViewers() {
    forEachClient([](ClientState& v) { if (v.furnaceWin.open) stillUsable(v); });
}

}  // namespace furnace
