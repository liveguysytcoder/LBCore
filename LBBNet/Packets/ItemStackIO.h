#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include "../../LBNet/Server/Clients.h"

using namespace std;

// ---------------------------------------------------------------------------
// Item stack wire formats + small helpers shared by CreativeContent,
// InventoryContent/InventorySlot and the ItemStackRequest handler.
//
// Two different layouts exist in protocol 2225 (metadata zip):
//
//  NetworkItemInstanceDescriptor (CreativeContent entries / group icons)
//      Id zigzag32 | Stack size u16 | Aux varuint | Block Runtime Id zigzag32 | User Data string
//
//  NetworkItemStackDescriptor (InventoryContent / InventorySlot / MobEquipment ...)
//      Id int16 | Stack size u16 | Aux varuint | has-NetId bool [NetId zigzag32] |
//      Block Runtime Id varuint(uint32) | User Data string
//
// "User Data" is a length-prefixed blob: int16 nbt-length-or--1 [version byte 1 + LE NBT],
// uint32 CanBePlacedOn count, uint32 CanBreak count (+ int64 blocking tick for shields).
// ---------------------------------------------------------------------------

void writeItemInstance(vector<uint8_t>& buf, int32_t networkId, uint16_t count, uint32_t aux,
                       int32_t blockRuntimeId, const uint8_t* nbt, size_t nbtLen);

void writeEmptyStackDescriptor(vector<uint8_t>& buf);
void writeStackDescriptor(vector<uint8_t>& buf, const ClientState::ItemStackSlot& slot);

// Max stack size (heuristic: this server has no per-item component data).
uint16_t maxStackSize(const string& name);

// Same item for stacking purposes (name, aux, block id and NBT all equal).
bool sameItem(const ClientState::ItemStackSlot& a, const ClientState::ItemStackSlot& b);
void clearSlot(ClientState::ItemStackSlot& s);
