#include "../Server/ToolRules.h"
#include "ItemStackRequestPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "ItemLookup.h"
#include "ItemStackIO.h"
#include "CreativeItemData.h"
#include "GameMode.h"
#include "Equipment.h"
#include "../World/ItemEntities.h"
#include "../Server/FurnaceUI.h"
#include "../Server/BrewingUI.h"
#include "../Server/Crafting.h"
#include "../Server/MapNet.h"
#include "../Server/Workstations.h"
#include "PlayerInventory.h"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <stdexcept>
#include <iostream>
#include <set>
#include <map>
#include <vector>

using namespace std;

// -----------------------------------------------------------------------
// Crafting (CraftRecipe / CraftRecipeAuto) is handled by Server/Crafting.cpp: the server looks at the grid, finds the
// recipe itself, takes the items and makes the result. Loom, grindstone, anvil, lab table and beacon actions are still
// parsed and refused.
//
// Scope note (older, still true for everything but crafting): this covers exactly the action types that occur during
// ordinary creative-mode inventory use -- moving items around the
// inventory/hotbar, dropping/destroying them, and pulling a new one out of
// the creative menu. It deliberately does NOT implement real crafting
// (CraftRecipe/CraftRecipeAuto/CraftRecipeOptional/CraftGrindstone/
// CraftLoom), lab tables, or beacons: this project has no crafting table,
// grindstone, loom, or beacon block yet, so those actions can't actually
// be triggered by anything a player can currently do. If one of those DOES
// arrive anyway, this handler stops processing that ItemStackRequest's
// remaining actions rather than guess at a field layout it hasn't
// confirmed -- see the `default` case below.
// -----------------------------------------------------------------------

namespace {
// ItemStackRequestActionType byte, as listed by Mojang's protocol docs for 1.26.70 (protocol 2259) and confirmed
// against real client bytes (server log: variant 12 + type 14 = CraftCreative, variant 18 + type 20 = CraftResults,
// variant 1 + type 1 = Place). On the wire every action is  [oneOf variant index][type byte][payload]  -- the variant
// index is the position in the packet's oneOf list (== type for 0..6, type-2 from type 9 on) and carries no extra
// information, so the type byte decides. Types 7 and 8 are never sent.
enum class Act { Take, Place, Swap, Drop, Destroy, Consume, Create, LabTable, Beacon, MineBlock,
                 CraftRecipe, CraftRecipeAuto, CraftCreative, CraftRecipeOptional, CraftRepair,
                 CraftLoom, CraftDiscPress, CraftNonImpl, CraftResults, Unknown };

Act actFromType(uint8_t type) {
    switch (type) {
        case 0: return Act::Take;           case 1: return Act::Place;          case 2: return Act::Swap;
        case 3: return Act::Drop;           case 4: return Act::Destroy;        case 5: return Act::Consume;
        case 6: return Act::Create;         case 9: return Act::LabTable;       case 10: return Act::Beacon;
        case 11: return Act::MineBlock;     case 12: return Act::CraftRecipe;   case 13: return Act::CraftRecipeAuto;
        case 14: return Act::CraftCreative; case 15: return Act::CraftRecipeOptional;
        case 16: return Act::CraftRepair;   case 17: return Act::CraftLoom;     case 18: return Act::CraftDiscPress;
        case 19: return Act::CraftNonImpl;  case 20: return Act::CraftResults;
        default: return Act::Unknown;
    }
}

// Container ids this project's simplified inventory model understands,
// confirmed against gophertunnel's real minecraft/protocol/container.go
// ContainerID enum (counted by iota).
constexpr uint8_t kContainerArmor = 6;
constexpr uint8_t kContainerCombinedHotBarAndInventory = 12;
constexpr uint8_t kContainerHotBar = 28;
constexpr uint8_t kContainerInventory = 29;
constexpr uint8_t kContainerOffhand = 34;
constexpr uint8_t kContainerCursor = 59;
constexpr uint8_t kContainerCreatedOutput = 60;

struct SlotKey {
    uint8_t containerId, slot;
    bool operator<(const SlotKey& o) const {
        return containerId != o.containerId ? containerId < o.containerId : slot < o.slot;
    }
};

struct SlotRef {
    ClientState::ItemStackSlot* slot = nullptr;
    uint8_t containerId = 0, slotNum = 0;
};

// Why the current request was refused, for the "[Brewing]" log line (only the first reason is kept).
const char* g_brewRefusal = nullptr;
bool g_brewingInvolved = false;          // the request named a brewing container
void brewRefuse(const char* why) { if (!g_brewRefusal) g_brewRefusal = why; }

SlotRef resolveSlot(ClientState& state, uint8_t containerId, uint8_t slotNum) {
    if (brewing::isBrewingContainer(containerId)) {
        g_brewingInvolved = true;
        if (brewing::Slot* b = brewing::slotFor(state, containerId, slotNum)) return {b, containerId, slotNum};
        brewRefuse(state.brewWin.open ? "a slot number that is not a bottle slot (1-3)" : "no brewing screen is open");
        return {};
    }
    switch (containerId) {
        case kContainerCombinedHotBarAndInventory:
        case kContainerHotBar:
        case kContainerInventory:
            if (slotNum < state.mainInventory.size())
                return {&state.mainInventory[slotNum], containerId, slotNum};
            break;
        case kContainerCursor:
            return {&state.cursorItem, containerId, slotNum};
        case kContainerOffhand:
            return {&state.offhandItem, containerId, slotNum};
        case kContainerArmor:
            if (slotNum < state.armorItems.size())
                return {&state.armorItems[slotNum], containerId, slotNum};
            break;
        default: break;
    }
    // Stonecutter / smithing table slots: the client's container number for them differs between versions, so the slot
    // number decides (never for the inventory containers).
    if (state.craftStation) {
        const int si = crafting::stationIndexFor(state, containerId, slotNum);
        if (si >= 0) return {&state.stationSlot[si], containerId, slotNum};
    }
    switch (containerId) {
        case crafting::kContainerCraftingInput: {
            // The 2x2 grid is slots 28..31, the crafting table's 3x3 grid 32..40 (usable only while the table is open).
            const int idx = crafting::gridIndexForSlot(state, slotNum);
            if (idx >= 0) return {&state.craftGrid[idx], containerId, slotNum};
            static bool warned = false;
            if (!warned) { warned = true; cout << "[Crafting] client used crafting slot " << int(slotNum) << " which is not a grid slot right now\n"; }
            break;
        }
        case furnace::kContainerIngredient:
        case furnace::kContainerFuel:
        case furnace::kContainerResult:
            if (furnace::Slot* f = furnace::slotFor(state, containerId)) return {f, containerId, slotNum};
            break;
        case kContainerCreatedOutput:
            // Deliberate simplification: real Dragonfly routes this (and
            // CraftingInput/Cursor) through one shared, larger "ui"
            // inventory with a fixed slot for the crafting result. This
            // project has no real crafting UI to share that inventory
            // with, so every reference to ContainerCreatedOutput --
            // whatever slot number the client used -- just resolves to
            // the one pendingCreatedOutput field. See
            // handleCraftCreative()'s comment.
            return {&state.pendingCreatedOutput, containerId, slotNum};
        default:
            break;
    }
    return {};
}

// StackRequestSlotInfo: FullContainerName { u8 container, optional<u32> dynamic id }, u8 Slot, then the
// ItemStackNetIdVariant. VERIFIED against real client bytes: the net id is a plain little-endian int32 (no variant
// index, no varint): e.g. "3c 00 32 fd ff ff ff" = container 60, no dynamic id, slot 50, net id -3 (a reference to the
// client request id of the same request), and an empty destination slot is "00 00 00 00".
struct RawSlotInfo { uint8_t containerId, slot; int32_t stackNetworkId; };

RawSlotInfo readSlotInfo(const vector<uint8_t>& data, size_t& offset) {
    RawSlotInfo info{};
    info.containerId = readUByte(data, offset);
    if (readBool(data, offset)) readUInt(data, offset); // Dynamic Id (optional u32) -- unused
    info.slot = readUByte(data, offset);
    info.stackNetworkId = readInt(data, offset);
    return info;
}

// May `item` (a whole stack of `count`) be put into this brewing slot?
bool brewAllows(const SlotRef& d, const ClientState::ItemStackSlot& item, int count) {
    const int idx = brewing::indexFor(d.containerId, d.slotNum);
    if (!brewing::mayPlace(idx, item)) { brewRefuse("this item does not go into that slot"); return false; }
    if (count > brewing::maxCount(idx)) { brewRefuse("a bottle slot holds one item"); return false; }
    return true;
}

int32_t issueStackId(ClientState& state, bool nowEmpty) {
    return nowEmpty ? 0 : state.nextStackNetworkId++;
}

// Curse of Binding (27): worn armor cannot be taken off outside creative.
bool bound(const ClientState& s, const ClientState::ItemStackSlot& it) {
    return s.gameMode != 1 && it.count && toolrules::enchantLevel(it, 27) > 0;
}

void transfer(ClientState& state, const RawSlotInfo& src, const RawSlotInfo& dst,
              uint8_t count, set<SlotKey>& touched, bool& failed) {
    SlotRef s = resolveSlot(state, src.containerId, src.slot);
    SlotRef d = resolveSlot(state, dst.containerId, dst.slot);
    if (!s.slot || !d.slot || s.slot->count == 0 || count == 0) { failed = true; return; }
    if (count > s.slot->count) count = s.slot->count;

    if (d.containerId == kContainerArmor && armorSlotForItem(s.slot->name) != d.slotNum) { failed = true; return; } // wrong armor slot
    if (s.containerId == kContainerArmor && bound(state, *s.slot)) { failed = true; return; }
    if (furnace::isFurnaceContainer(d.containerId) && !furnace::placeAllowed(d.containerId, *s.slot)) { failed = true; return; }   // output: take only, fuel: fuel only
    if (brewing::isBrewingContainer(d.containerId) && !brewAllows(d, *s.slot, 1)) { failed = true; return; }
    const uint16_t maxStack = d.containerId == kContainerArmor ||
                              (brewing::isBrewingContainer(d.containerId) && brewing::maxCount(brewing::indexFor(d.containerId, d.slotNum)) == 1)
                              ? (uint16_t)1 : maxStackSize(s.slot->name);
    if (brewing::isBrewingContainer(d.containerId) && count > maxStack) count = (uint8_t)maxStack;   // an empty bottle slot takes one
    if (d.slot->count != 0) {
        if (!sameItem(*d.slot, *s.slot)) { failed = true; return; }   // occupied by something else
        if (d.slot->count >= maxStack)   { failed = true; return; }   // already full
        if (d.slot->count + count > maxStack) count = (uint8_t)(maxStack - d.slot->count); // fill it, keep the rest
    }

    if (d.slot->count == 0) {            // moving into an empty slot: copy the whole item identity
        d.slot->name = s.slot->name;
        d.slot->aux = s.slot->aux;
        d.slot->blockRuntimeId = s.slot->blockRuntimeId;
        d.slot->nbt = s.slot->nbt;
    }
    d.slot->count += count;
    s.slot->count -= count;
    if (s.slot->count == 0) clearSlot(*s.slot);

    s.slot->stackNetworkId = issueStackId(state, s.slot->count == 0);
    d.slot->stackNetworkId = issueStackId(state, false);
    touched.insert({s.containerId, s.slotNum});
    touched.insert({d.containerId, d.slotNum});
}

void swapSlots(ClientState& state, const RawSlotInfo& a, const RawSlotInfo& b, set<SlotKey>& touched, bool& failed) {
    SlotRef sa = resolveSlot(state, a.containerId, a.slot);
    SlotRef sb = resolveSlot(state, b.containerId, b.slot);
    if (!sa.slot || !sb.slot) { failed = true; return; }
    if (sb.containerId == kContainerArmor && sa.slot->count && armorSlotForItem(sa.slot->name) != sb.slotNum) { failed = true; return; }
    if (sa.containerId == kContainerArmor && sb.slot->count && armorSlotForItem(sb.slot->name) != sa.slotNum) { failed = true; return; }
    if (furnace::isFurnaceContainer(sa.containerId) && sb.slot->count && !furnace::placeAllowed(sa.containerId, *sb.slot)) { failed = true; return; }
    if (furnace::isFurnaceContainer(sb.containerId) && sa.slot->count && !furnace::placeAllowed(sb.containerId, *sa.slot)) { failed = true; return; }
    if (brewing::isBrewingContainer(sa.containerId) && sb.slot->count && !brewAllows(sa, *sb.slot, sb.slot->count)) { failed = true; return; }
    if (brewing::isBrewingContainer(sb.containerId) && sa.slot->count && !brewAllows(sb, *sa.slot, sa.slot->count)) { failed = true; return; }
    if ((sa.containerId == kContainerArmor && bound(state, *sa.slot)) || (sb.containerId == kContainerArmor && bound(state, *sb.slot))) { failed = true; return; }
    std::swap(sa.slot->name, sb.slot->name);
    std::swap(sa.slot->count, sb.slot->count);
    std::swap(sa.slot->aux, sb.slot->aux);
    std::swap(sa.slot->blockRuntimeId, sb.slot->blockRuntimeId);
    std::swap(sa.slot->nbt, sb.slot->nbt);
    sa.slot->stackNetworkId = issueStackId(state, sa.slot->count == 0);
    sb.slot->stackNetworkId = issueStackId(state, sb.slot->count == 0);
    touched.insert({sa.containerId, sa.slotNum});
    touched.insert({sb.containerId, sb.slotNum});
}

void removeFromSlot(ClientState& state, const RawSlotInfo& src, uint8_t count, set<SlotKey>& touched, bool& failed) {
    SlotRef s = resolveSlot(state, src.containerId, src.slot);
    if (!s.slot || s.slot->count == 0) { failed = true; return; }
    if (count > s.slot->count) count = s.slot->count;
    s.slot->count -= count;
    if (s.slot->count == 0) clearSlot(*s.slot);
    s.slot->stackNetworkId = issueStackId(state, s.slot->count == 0);
    touched.insert({s.containerId, s.slotNum});
}


void handleCraftCreative(ClientState& state, uint32_t creativeItemNetworkId, set<SlotKey>& touched, bool& failed) {
    // Creative Net Id -> the same table CreativeContent was built from (see CreativeItems.cpp).
    const CreativeItemDef* item = creativeItemByNetId(creativeItemNetworkId);
    if (!item) { failed = true; return; } // not a valid id -- reject instead of guessing
    if (state.craftOutputPending && state.pendingCreatedOutput.count > 0) { failed = true; return; } // an uncollected crafting result is there
    ClientState::ItemStackSlot& out = state.pendingCreatedOutput;
    out.name = item->name;
    out.aux = item->aux;
    out.blockRuntimeId = creativeWireBlockId(*item);
    out.nbt.assign(reinterpret_cast<const char*>(kCreativeNbtBlob + item->nbtOffset), item->nbtLen);
    out.count = maxStackSize(item->name);   // taking an item from the creative menu gives a full stack
    out.stackNetworkId = issueStackId(state, false);
    touched.insert({kContainerCreatedOutput, 50});
}

void sendItemStackResponse(int sock, sockaddr_in clientAddr, ClientState& state,
                            int32_t requestId, const set<SlotKey>& touched, bool failed) {
    // ItemStackResponsePacketPayload (protocol 2225, dev note us1418592 / us1404359):
    //   Responses array { Result u8, Client Request Id zigzag32, Containers (optional) }
    // "Containers" is written as a presence byte that is only set when Result == Success.
    // A Success with nothing touched therefore still writes presence=1 + an empty array.
    vector<uint8_t> packet;
    writeVarInt(packet, 148); // ItemStackResponse

    writeVarInt(packet, 1);                    // Responses: one response per request
    writeUByte(packet, failed ? 1 : 0);        // Result: 0 = Success, 1 = Error (client rolls the move back)
    writeZigZag32(packet, requestId);          // Client Request Id

    writeBool(packet, !failed);                // Containers present iff Success
    if (!failed) {
        map<uint8_t, vector<uint8_t>> byContainer;
        for (const SlotKey& k : touched) byContainer[k.containerId].push_back(k.slot);

        writeVarInt(packet, static_cast<uint32_t>(byContainer.size()));
        for (const auto& entry : byContainer) {
            const uint8_t containerId = entry.first;
            const vector<uint8_t>& slots = entry.second;

            writeUByte(packet, containerId); // FullContainerName.Container Name
            writeBool(packet, false);        // FullContainerName.Dynamic Id -- absent

            writeVarInt(packet, static_cast<uint32_t>(slots.size()));
            for (uint8_t slotNum : slots) {
                SlotRef ref = resolveSlot(state, containerId, slotNum);
                uint16_t count = ref.slot ? ref.slot->count : 0;
                int32_t netId = ref.slot ? ref.slot->stackNetworkId : 0;

                writeUByte(packet, slotNum);                  // Requested Slot
                writeUByte(packet, slotNum);                  // Slot
                writeUByte(packet, static_cast<uint8_t>(count)); // Amount
                writeBool(packet, count > 0 && netId > 0);    // Item Stack Net Id: presence (only for non-empty slots)
                if (count > 0 && netId > 0) writeZigZag32(packet, netId);
                writeString(packet, "");                      // Custom Name (unredacted)
                writeString(packet, "");                      // Custom Name (redacted/filtered)
                writeZigZag32(packet, 0);                     // Durability Correction
            }
        }
    }

    queueGamePacket(state, packet);
    flushGamePackets(sock, clientAddr, state);
}
// Everything an item request can change while a brewing screen is involved, so a refused one changes nothing.
struct Snapshot {
    decltype(ClientState::mainInventory) main;
    decltype(ClientState::armorItems) armor;
    ClientState::ItemStackSlot cursor, offhand, created, grid[13], station[3], stand[brewing::kSlots];
    bool outputPending = false, hasStand = false;

    explicit Snapshot(ClientState& s)
        : main(s.mainInventory), armor(s.armorItems), cursor(s.cursorItem), offhand(s.offhandItem), created(s.pendingCreatedOutput),
          outputPending(s.craftOutputPending) {
        for (int i = 0; i < 13; i++) grid[i] = s.craftGrid[i];
        for (int i = 0; i < 3; i++) station[i] = s.stationSlot[i];
        if (const brewing::State* b = brewing::openState(s)) {
            hasStand = true;
            for (int i = 0; i < brewing::kSlots; i++) stand[i] = b->slot[i];
        }
    }
    void restore(ClientState& s) const {
        s.mainInventory = main; s.armorItems = armor; s.cursorItem = cursor; s.offhandItem = offhand;
        s.pendingCreatedOutput = created; s.craftOutputPending = outputPending;
        for (int i = 0; i < 13; i++) s.craftGrid[i] = grid[i];
        for (int i = 0; i < 3; i++) s.stationSlot[i] = station[i];
        if (brewing::State* b = hasStand ? brewing::openState(s) : nullptr)
            for (int i = 0; i < brewing::kSlots; i++) b->slot[i] = stand[i];
    }
};
} // namespace

namespace {
// ItemDescriptor (oneOf<Empty, ItemName, Molang, ItemTag>): [variant index][descriptor type] + payload
// (0 empty, 1 item name + aux varint32, 2 molang string + int16, 3 tag string). Verified for ItemName in real bytes.
void skipItemDescriptor(const vector<uint8_t>& data, size_t& offset) {
    readVarInt(data, offset);                                // oneOf variant index
    uint8_t type = readUByte(data, offset);
    switch (type) {
        case 0: break;
        case 1: readString(data, offset); readZigZag32(data, offset); break;
        case 2: readString(data, offset); readShort(data, offset); break;
        case 3: readString(data, offset); break;
        default: throw std::out_of_range("bad item descriptor type");
    }
}
// CraftResults entry (ItemStackRequestNetworkItemInstanceDescriptor), verified against real bytes:
// ItemDescriptor, u16 stack size, varuint32 block runtime id, user data (varuint length + bytes).
void skipResultItem(const vector<uint8_t>& data, size_t& offset) {
    skipItemDescriptor(data, offset);
    readUShort(data, offset);
    readVarInt(data, offset);
    uint32_t len = readVarInt(data, offset);
    if (len > data.size() - offset) throw std::out_of_range("user data longer than packet");
    offset += len;
}
bool touchesEquipment(const ClientState& st, const set<SlotKey>& touched) {
    for (const SlotKey& k : touched)
        if (k.containerId == kContainerArmor || k.containerId == kContainerOffhand) return true;
        else if ((k.containerId == kContainerHotBar || k.containerId == kContainerInventory ||
                  k.containerId == kContainerCombinedHotBarAndInventory) && k.slot == st.selectedHotbarSlot) return true;
    return false;
}
} // namespace

namespace {
// Skips the fields of one action (type byte already read). Throws std::out_of_range for a type this server does not know.
void skipActionFields(uint8_t type, const vector<uint8_t>& data, size_t& offset) {
    switch (type) {
        case 0: case 1: readUByte(data, offset); readSlotInfo(data, offset); readSlotInfo(data, offset); break;
        case 2: readSlotInfo(data, offset); readSlotInfo(data, offset); break;
        case 3: readUByte(data, offset); readSlotInfo(data, offset); readBool(data, offset); break;
        case 4: case 5: readUByte(data, offset); readSlotInfo(data, offset); break;
        case 6: readUByte(data, offset); break;
        case 9: case 19: break;
        case 10: readZigZag32(data, offset); readZigZag32(data, offset); break;
        case 11: readZigZag32(data, offset); readZigZag32(data, offset); readZigZag32(data, offset); break;
        case 12: case 14: readVarInt(data, offset); readUByte(data, offset); break;
        case 13: {
            readVarInt(data, offset);
            const size_t afterId = offset;
            auto skip = [&](bool two) {
                offset = afterId + (two ? 2 : 1);
                uint32_t n = readVarInt(data, offset);
                if (n > 64) throw std::out_of_range("implausible ingredient count");
                for (uint32_t i = 0; i < n; i++) { skipItemDescriptor(data, offset); readUShort(data, offset); }
            };
            try { skip(false); } catch (const std::exception&) { skip(true); }
            break;
        }
        case 15: readVarInt(data, offset); readInt(data, offset); break;
        case 16: readVarInt(data, offset); readZigZag32(data, offset); break;
        case 17: case 18: readString(data, offset); readUByte(data, offset); break;
        case 20: { uint32_t n = readVarInt(data, offset); if (n > 64) throw std::out_of_range("implausible result count"); for (uint32_t i = 0; i < n; i++) skipResultItem(data, offset); readUByte(data, offset); break; }
        default: throw std::out_of_range("unknown action type");
    }
}

// The request's text list (what the player typed in the anvil's name field) comes AFTER the actions, but the anvil action needs it,
// so it is read first by walking over the actions. Empty if the walk fails; the real parse below then reports the problem.
vector<string> scanFilterStrings(const vector<uint8_t>& data, size_t offset) {
    vector<string> out;
    try {
        uint32_t actions = readVarInt(data, offset);
        if (actions > 64) return out;
        for (uint32_t a = 0; a < actions; a++) { readVarInt(data, offset); const uint8_t t = readUByte(data, offset); skipActionFields(t, data, offset); }
        uint32_t n = readVarInt(data, offset);
        if (n > 64) return out;
        for (uint32_t i = 0; i < n; i++) out.push_back(readString(data, offset));
    } catch (const std::exception&) { out.clear(); }
    return out;
}
}  // namespace

// Reads ONE ItemStackRequest (Client Request Id varint32, Actions array, strings-to-filter array, filter origin
// int32) and answers it. Throws std::out_of_range on a malformed packet.
bool processItemStackRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                             const vector<uint8_t>& data, size_t& offset) {
    int32_t requestId = readZigZag32(data, offset);
    set<SlotKey> touched;
    bool stopEarly = false, failed = false;
    set<int> craftedSlots;            // grid slots the server already emptied for a craft in this request
    bool inventoryChanged = false;
    furnace::beforeRequest(state);
    if (state.craftTableOpen || state.craftStation) crafting::tableStillUsable(state);   // closes the table / stonecutter / smithing table when it was broken / the player left
    if (state.furnaceWin.open) furnace::stillUsable(state);        // same for a furnace screen
    if (state.brewWin.open) brewing::stillUsable(state);
    g_brewRefusal = nullptr;
    g_brewingInvolved = false;
    const Snapshot before(state);
    vector<ClientState::ItemStackSlot> thrownItems;            // thrown only once the whole request is known to stand
    auto noteCraft = [&](const crafting::CraftResult& cr) {
        if (!cr.ok) { failed = true; return; }
        for (int g : cr.touchedGrid) {
            craftedSlots.insert(crafting::slotForGridIndex(g));
            touched.insert({crafting::kContainerCraftingInput, uint8_t(crafting::slotForGridIndex(g))});
        }
        for (const auto& st : cr.touchedStation) {
            craftedSlots.insert(st.second);
            touched.insert({uint8_t(st.first), uint8_t(st.second)});
        }
        touched.insert({kContainerCreatedOutput, 50});
        if (cr.touchedInventory) inventoryChanged = true;
    };

    vector<maps::MapSpec> newMaps;                             // cartography: applied only if the request stands
    vector<int64_t> lockMaps;
    const bool atCartography = state.craftStation == crafting::kStationCartography;
    bool cartographyLogged = false;
    auto logCartography = [&](const char* action, uint32_t recipe) {
        if (cartographyLogged) return;
        cartographyLogged = true;
        cout << "[Cartography] request: action=" << action << ", recipe=" << recipe << "\n";
    };

    // Anvil, grindstone, loom, enchanting table (Workstations.cpp): the server did the work itself.
    auto noteWork = [&](const workstation::Outcome& w) {
        if (!w.ok) { failed = true; return; }
        for (int slot : w.consumedSlots) craftedSlots.insert(slot);
        for (const auto& t : w.touched) touched.insert({uint8_t(t.first), uint8_t(t.second)});
        if (w.producedOutput) touched.insert({kContainerCreatedOutput, 50});
        if (w.inventoryChanged) inventoryChanged = true;
        newMaps.insert(newMaps.end(), w.newMaps.begin(), w.newMaps.end());
        lockMaps.insert(lockMaps.end(), w.lockMaps.begin(), w.lockMaps.end());
    };
    const vector<string> filterStrings = state.craftStation ? scanFilterStrings(data, offset) : vector<string>();

    uint32_t actionCount = readVarInt(data, offset);
    if (actionCount > 64) throw std::out_of_range("implausible action count");
    try {
    for (uint32_t a = 0; a < actionCount && !stopEarly; a++) {
        readVarInt(data, offset);                       // oneOf variant index (redundant, see actFromType)
        const uint8_t id = readUByte(data, offset);     // ItemStackRequestActionType
        // A request is all or nothing: once one action failed, the actions after it are read (to stay in step with the packet) but
        // not applied. Otherwise the client's "Consume" that follows a refused craft would still take the ingredients.
        if (failed && actFromType(id) != Act::Unknown) { skipActionFields(id, data, offset); continue; }
        switch (actFromType(id)) {
            case Act::Take:
            case Act::Place: {
                uint8_t count = readUByte(data, offset);
                RawSlotInfo src = readSlotInfo(data, offset);
                RawSlotInfo dst = readSlotInfo(data, offset);
                transfer(state, src, dst, count, touched, failed);
                break;
            }
            case Act::Swap: {
                RawSlotInfo a1 = readSlotInfo(data, offset);
                RawSlotInfo b1 = readSlotInfo(data, offset);
                swapSlots(state, a1, b1, touched, failed);
                break;
            }
            case Act::Drop: {
                uint8_t count = readUByte(data, offset);
                RawSlotInfo src = readSlotInfo(data, offset);
                readBool(data, offset); // Randomly
                SlotRef from = resolveSlot(state, src.containerId, src.slot);
                if (!from.slot || from.slot->count == 0 || count == 0) { failed = true; break; }
                ClientState::ItemStackSlot thrown = *from.slot;
                thrown.count = min<uint16_t>(count, thrown.count);
                bool dropFailed = false;
                removeFromSlot(state, src, count, touched, dropFailed);
                if (dropFailed) failed = true;
                else thrownItems.push_back(thrown);
                break;
            }
            case Act::Destroy:
            case Act::Consume: {
                uint8_t count = readUByte(data, offset);
                RawSlotInfo src = readSlotInfo(data, offset);
                // The server already took the ingredients when it handled CraftRecipe; the client's Consume for the
                // same grid slot must not take them a second time.
                if ((src.containerId == crafting::kContainerCraftingInput || (state.craftStation && !crafting::containerIsInventory(src.containerId))) && craftedSlots.erase(src.slot)) {
                    touched.insert({src.containerId, src.slot});
                    break;
                }
                removeFromSlot(state, src, count, touched, failed);
                break;
            }
            case Act::Create:
                readUByte(data, offset); // Results Index
                break;
            case Act::LabTable:
            case Act::CraftNonImpl:
                break; // dataless
            case Act::Beacon:
                readZigZag32(data, offset); readZigZag32(data, offset);
                break;
            case Act::MineBlock:
                readZigZag32(data, offset); readZigZag32(data, offset); readZigZag32(data, offset);
                break; // HUD durability prediction (slot, durability, stack net id variant): all three are varint32 (zigzag), NOT a fixed 4-byte int
            case Act::CraftCreative: {
                uint32_t creativeId = readVarInt(data, offset);
                readUByte(data, offset); // Number of requested crafts
                if (gm::canUseCreativeMenu(state.gameMode)) handleCraftCreative(state, creativeId, touched, failed);
                else { cout << "[Bedrock] Ignored creative-menu item request -- not allowed in " << gm::name(state.gameMode) << " mode\n"; failed = true; }
                break;
            }
            // Real crafting is not implemented: parse the fields so the rest of the packet stays aligned, then reject.
            case Act::CraftRecipe: {
                const uint32_t recipeId = readVarInt(data, offset);
                const int times = readUByte(data, offset);
                if (atCartography) {
                    logCartography("CraftRecipe(12)", recipeId);
                    if (times == 1) noteWork(workstation::cartographyCraft(state));
                    else { cout << "[Cartography] refused: craft count " << times << "\n"; failed = true; }
                }
                else if (state.craftStation == crafting::kStationEnchant) noteWork(workstation::enchantPick(state, recipeId));
                else noteCraft(state.craftStation ? crafting::craftAtStation(state, recipeId, times) : crafting::craftFromGrid(state, recipeId, times));
                break;
            }
            case Act::CraftRecipeAuto: {
                const uint32_t recipeId = readVarInt(data, offset);
                const size_t afterId = offset;
                int times = readUByte(data, offset);
                auto skipIngredients = [&](size_t from, bool twoCounts) {
                    offset = from + (twoCounts ? 2 : 1);
                    uint32_t n = readVarInt(data, offset);
                    if (n > 64) throw std::out_of_range("implausible ingredient count");
                    for (uint32_t i = 0; i < n; i++) { skipItemDescriptor(data, offset); readUShort(data, offset); }
                };
                try { skipIngredients(afterId, false); }
                catch (const std::exception&) {
                    // Some protocol versions send two counts (requested crafts, times crafted) before the ingredients.
                    skipIngredients(afterId, true);
                    cout << "[Crafting] auto-craft request used the two-count layout\n";
                }
                if (times < 1) times = 1;
                if (atCartography) {
                    logCartography("CraftRecipeAuto(13)", recipeId);
                    if (times == 1) noteWork(workstation::cartographyCraft(state));
                    else { cout << "[Cartography] refused: craft count " << times << "\n"; failed = true; }
                    break;
                }
                noteCraft(crafting::craftAuto(state, recipeId, times));
                break;
            }
            case Act::CraftRecipeOptional: {          // anvil: repair / combine / rename. The new name is in the request's text list.
                const uint32_t recipeId = readVarInt(data, offset);
                const int32_t nameIndex = readInt(data, offset);
                if (atCartography) {
                    logCartography("CraftRecipeOptional(15)", recipeId);
                    noteWork(workstation::cartographyCraft(state));
                    break;
                }
                const string typed = nameIndex >= 0 && size_t(nameIndex) < filterStrings.size() ? filterStrings[size_t(nameIndex)] : string();
                noteWork(workstation::anvilCraft(state, typed));
                break;
            }
            case Act::CraftRepair:                    // grindstone (recipe network id, repair cost): the server works both out itself
                readVarInt(data, offset); readZigZag32(data, offset);
                noteWork(workstation::grindstoneCraft(state));
                break;
            case Act::CraftLoom: {
                const string pattern = readString(data, offset);
                const int times = readUByte(data, offset);
                noteWork(workstation::loomCraft(state, pattern, times));
                break;
            }
            case Act::CraftDiscPress:
                readString(data, offset); readUByte(data, offset); failed = true; break;
            case Act::CraftResults: {
                // Part of the normal creative flow (CraftCreative, CraftResults, Place): informational, not a failure.
                uint32_t n = readVarInt(data, offset);
                if (n > 64) throw std::out_of_range("implausible result count");
                for (uint32_t i = 0; i < n; i++) skipResultItem(data, offset);
                readUByte(data, offset); // times crafted
                break;
            }
            case Act::Unknown:
            default:
                cout << "[ItemStackRequest] Unsupported action type " << (int)id << " -- stopping this request's remaining actions\n";
                stopEarly = true; failed = true;
                break;
        }
    }

    } catch (const std::exception&) {       // a malformed request: undo a brewing one, otherwise finish the drops already made
        if (g_brewingInvolved || before.hasStand || atCartography) before.restore(state);
        else for (const auto& t : thrownItems) throwDroppedItem(state, t);
        throw;
    }

    const bool rolledBack = failed && (g_brewingInvolved || before.hasStand || atCartography);
    if (rolledBack) {
        before.restore(state);
        if (g_brewingInvolved)
            cout << "[Brewing] request " << requestId << " from " << state.displayName << " refused: "
                 << (g_brewRefusal ? g_brewRefusal : "an action could not be applied (empty or full slot, or a different item)") << "\n";
    } else {
        for (const auto& t : thrownItems) throwDroppedItem(state, t);
    }
    if (!failed) {
        for (const maps::MapSpec& m : newMaps) maps::add(m);
        for (int64_t id : lockMaps) maps::lock(id);
    }
    sendItemStackResponse(sock, clientAddr, state, requestId, touched, failed);
    if (!failed && atCartography) {              // the client needs the picture of every map it now sees
        set<int64_t> ids;
        for (const SlotKey& k : touched) {
            const SlotRef ref = resolveSlot(state, k.containerId, k.slot);
            if (ref.slot && maps::idOf(*ref.slot)) ids.insert(maps::idOf(*ref.slot));
        }
        for (int64_t id : lockMaps) ids.insert(id);
        for (int64_t id : ids) maps::sendMap(state, id);
    }
    if (!failed && state.craftStation) workstation::afterRequest(sock, clientAddr, state);       // enchanting table: new options for a new item
    bool touchedFurnace = false;
    for (const SlotKey& k : touched) if (furnace::isFurnaceContainer(k.containerId)) touchedFurnace = true;
    if (touchedFurnace && !failed) furnace::afterPlayerChange(state);
    bool touchedBrewing = false;
    for (const SlotKey& k : touched) if (brewing::isBrewingContainer(k.containerId)) touchedBrewing = true;
    if (touchedBrewing && !failed) brewing::afterPlayerChange(state);
    if (inventoryChanged && !failed) resyncInventory(state);
    if (!failed && touchesEquipment(state, touched)) broadcastEquipment(state);
    if (stopEarly) return false;

    uint32_t filterCount = readVarInt(data, offset);
    if (filterCount > 64) throw std::out_of_range("implausible filter count");
    for (uint32_t f = 0; f < filterCount; f++) readString(data, offset);
    readInt(data, offset); // filter origin (int32)
    return true;
}

void handleItemStackRequest(int sock, sockaddr_in clientAddr, ClientState& state,
                             const vector<uint8_t>& data, size_t offset) {
    const size_t start = offset;
    static const bool logAll = getenv("LB_LOG_ITEMSTACK") && atoi(getenv("LB_LOG_ITEMSTACK")) != 0;
    auto hexdump = [&] {
        for (size_t i = start; i < data.size() && i < start + 200; i++) { char b[4]; snprintf(b, sizeof b, " %02x", data[i]); cout << b; }
        cout << "\n";
    };
    if (logAll) { cout << "[ItemStackRequest] (LB_LOG_ITEMSTACK) request bytes:"; hexdump(); }
    try {
        uint32_t requestCount = readVarInt(data, offset);
        if (requestCount > 32) throw std::out_of_range("implausible request count");
        for (uint32_t r = 0; r < requestCount; r++)
            if (!processItemStackRequest(sock, clientAddr, state, data, offset)) return;
    } catch (const std::exception& e) {
        cout << "[ItemStackRequest] could not decode request (" << e.what() << ", " << (data.size() - start) << " bytes). Hex:";
        hexdump();
    }
}
