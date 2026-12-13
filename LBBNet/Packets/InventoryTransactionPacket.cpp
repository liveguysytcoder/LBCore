#include "InventoryTransactionPacket.h"
#include "DataTypeHelper.h"
#include "ItemUse.h"
#include "GameMode.h"
#include "ItemLookup.h"
#include "ItemStackIO.h"
#include "PlayerInventory.h"
#include "../World/ItemEntities.h"
#include <iostream>
#include <stdexcept>

namespace {
struct Desc { int16_t id; uint16_t count; };
struct DropTx { int slot = -1; int16_t id = 0; uint16_t count = 0; };

Desc readDesc(const vector<uint8_t>& d, size_t& off) {
    Desc r;
    r.id = readShort(d, off);
    r.count = readUShort(d, off);
    readVarInt(d, off);                                    // aux
    if (readBool(d, off)) readZigZag32(d, off);            // stack net id
    readVarInt(d, off);                                    // block runtime id
    const uint32_t extra = readVarInt(d, off);
    if (off + extra > d.size()) throw std::out_of_range("item user data");
    off += extra;
    return r;
}

// Normal transaction (type 0): a drop is a "world interaction" action (source 2) holding the thrown item, plus a
// container action (source 0, container 0 = inventory) naming the slot. docStyle: every optional has a presence byte.
bool parseDrop(const vector<uint8_t>& d, size_t off, bool docStyle, DropTx& out) {
    try {
        const int32_t legacyId = readZigZag32(d, off);
        if (docStyle ? readBool(d, off) : (legacyId != 0)) {
            const uint32_t n = readVarInt(d, off);
            if (n > 64) return false;
            for (uint32_t i = 0; i < n; i++) { readUByte(d, off); const uint32_t c = readVarInt(d, off); if (c > 64) return false; off += c; }
        }
        if (readVarInt(d, off) != 0) return false;         // not a Normal transaction
        const uint32_t actions = readVarInt(d, off);
        if (actions == 0 || actions > 64) return false;
        for (uint32_t i = 0; i < actions; i++) {
            const uint32_t source = readVarInt(d, off);
            int32_t container = -1;
            if (docStyle) {
                if (readBool(d, off)) container = (int8_t)readUByte(d, off);
                if (readBool(d, off)) readVarInt(d, off);
            } else {
                if (source == 0 || source == 99999) container = readZigZag32(d, off);
                else if (source == 2) readVarInt(d, off);
            }
            const uint32_t slot = readVarInt(d, off);
            readDesc(d, off);                              // old item
            const Desc now = readDesc(d, off);             // new item
            if (source == 2) { out.id = now.id; out.count = now.count; }
            else if (source == 0 && container == 0 && slot < 36) out.slot = (int)slot;
        }
        return off <= d.size();
    } catch (const std::exception&) { return false; }
}

// Only the server's own copy of the stack is ever dropped; the client's item data is just checked against it.
void dropFromInventory(ClientState& s, const DropTx& t) {
    if (t.slot >= 0 && t.count > 0 && s.gameMode != gm::Spectator) {
        ClientState::ItemStackSlot& slot = s.mainInventory[t.slot];
        if (slot.count >= t.count && itemIdForName(slot.name) == t.id) {
            ClientState::ItemStackSlot thrown = slot;
            thrown.count = t.count;
            slot.count = (uint16_t)(slot.count - t.count);
            if (slot.count == 0) clearSlot(slot);
            slot.stackNetworkId = slot.count == 0 ? 0 : s.nextStackNetworkId++;
            throwDroppedItem(s, thrown);
        }
    }
    resyncInventory(s);                                    // matches the client, or undoes a rejected drop
}
}  // namespace

// Standalone InventoryTransaction (id 30). Real clients send placement / right-click inside PlayerAuthInput
// (see PlayerAuthInputPacket.cpp); this path handles the standalone UseItem type for clients that still use it.
// Other types (Normal, UseItemOnEntity, ReleaseItem, Mismatch) need nothing from this server yet.
void handleInventoryTransaction(int sock, sockaddr_in clientAddr, ClientState& state,
                                 const vector<uint8_t>& data, size_t offset) {
    ItemUseTx tx;
    const size_t start = offset;
    for (int style = 0; style < 2; style++) {
        DropTx drop;
        if (parseDrop(data, start, style == 0, drop) && drop.count > 0) { dropFromInventory(state, drop); return; }
    }
    if (!readItemUseTransaction(data, offset, /*standalone=*/true, tx)) {
        std::cout << "[PlaceDebug] InventoryTransaction not decoded, bytes:" << std::hex;
        for (size_t i = start; i < data.size(); i++) std::cout << ' ' << (int)data[i];
        std::cout << std::dec << "\n";
        return;
    }
    handleItemUse(sock, clientAddr, state, tx);
}
