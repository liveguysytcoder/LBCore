#include "Bucket.h"
#include "BlockPlacement.h"
#include "BlockSounds.h"
#include "GameMode.h"
#include "InventoryContentPacket.h"
#include "ItemStackIO.h"
#include "PlayerInventory.h"
#include "ReachCheck.h"
#include "UpdateBlockBroadcast.h"
#include "BlockHash.h"
#include "../Server/Protection.h"
#include "../World/ItemEntities.h"
#include "../World/Liquids.h"
#include "../World/WorldEdits.h"
#include <iostream>

namespace {
constexpr const char* kEmpty = "minecraft:bucket";
constexpr const char* kWater = "minecraft:water_bucket";
constexpr const char* kLava = "minecraft:lava_bucket";

const char* filledName(liquid::Kind k) { return k == liquid::Kind::Lava ? kLava : kWater; }

// Puts the client's screen back to the server's truth for one cell (both layers) and the held slot.
void resendCell(ClientState& s, int32_t x, int32_t y, int32_t z) {
    sendUpdateBlockTo(s, x, y, z, trueBlockHashAt(x, y, z));
    static const int32_t air = defaultBlockHash("minecraft:air");
    static const int32_t water = computeBlockHash("minecraft:water", {{"liquid_depth", BlockStateValue::ofInt(0)}});
    sendUpdateBlockLayerTo(s, x, y, z, liquid::cellAt(x, y, z).inLayer1 ? water : air, 1);
}

void resendAll(int sock, sockaddr_in addr, ClientState& s, const ItemUseTx& tx, int32_t nx, int32_t ny, int32_t nz, uint8_t sel) {
    resendCell(s, tx.bx, tx.by, tx.bz);
    resendCell(s, nx, ny, nz);
    sendInventorySlot(sock, addr, s, InventoryWindowId::Inventory, sel, s.mainInventory[sel]);
}

void setSlot(ClientState& s, ClientState::ItemStackSlot& slot, const char* name, uint16_t count) {
    slot = ClientState::ItemStackSlot();
    slot.name = name;
    slot.count = count;
    slot.stackNetworkId = s.nextStackNetworkId++;
    ResolvedItem r;
    if (resolveItemName(name, 0, r)) { slot.aux = r.aux; slot.blockRuntimeId = r.blockRuntimeId; slot.nbt = r.nbt; }
}

void giveFilled(int sock, sockaddr_in addr, ClientState& s, uint8_t sel, liquid::Kind k, int32_t x, int32_t y, int32_t z) {
    ClientState::ItemStackSlot& slot = s.mainInventory[sel];
    if (gm::isCreative(s.gameMode)) {                       // creative: never uses the empty bucket up, adds one filled bucket if missing
        for (const auto& it : s.mainInventory) if (it.count && it.name == filledName(k)) return;
        ResolvedItem r{filledName(k), 0, 0, ""};
        resolveItemName(filledName(k), 0, r);
        if (addItemToInventory(s, r, 1) > 0) resyncInventory(s);
        return;
    }
    if (slot.count <= 1) {
        setSlot(s, slot, filledName(k), 1);
        sendInventorySlot(sock, addr, s, InventoryWindowId::Inventory, sel, slot);
        return;
    }
    slot.count--;
    slot.stackNetworkId = s.nextStackNetworkId++;
    ResolvedItem r{filledName(k), 0, 0, ""};
    resolveItemName(filledName(k), 0, r);
    if (addItemToInventory(s, r, 1) < 1) {                  // inventory full: it drops next to the block
        ClientState::ItemStackSlot drop;
        drop.name = r.name; drop.aux = r.aux; drop.blockRuntimeId = r.blockRuntimeId; drop.nbt = r.nbt; drop.count = 1;
        spawnBlockDrop(drop, x, y, z);
    }
    resyncInventory(s);
}

void emptyHeld(int sock, sockaddr_in addr, ClientState& s, uint8_t sel) {
    if (gm::isCreative(s.gameMode)) return;                 // creative keeps the full bucket
    setSlot(s, s.mainInventory[sel], kEmpty, 1);
    sendInventorySlot(sock, addr, s, InventoryWindowId::Inventory, sel, s.mainInventory[sel]);
}
}  // namespace

bool isBucketItem(const std::string& n) { return n == kEmpty || n == kWater || n == kLava; }

void handleBucketUse(int sock, sockaddr_in addr, ClientState& s, const ItemUseTx& tx) {
    const uint8_t sel = s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0;
    int32_t nx = tx.bx, ny = tx.by, nz = tx.bz;
    switch (tx.face) {
        case 0: ny--; break; case 1: ny++; break; case 2: nz--; break;
        case 3: nz++; break; case 4: nx--; break; case 5: nx++; break; default: break;
    }
    const std::string item = s.mainInventory[sel].name;
    const auto refuse = [&]() { resendAll(sock, addr, s, tx, nx, ny, nz, sel); };

    if (!gm::canBuild(s.gameMode) || !withinReach(s, tx.bx, tx.by, tx.bz)) { refuse(); return; }

    if (item == kEmpty) {
        if (!protect::guard(s, protect::Action::BreakBlock, item)) { refuse(); return; }
        liquid::Kind k = liquid::Kind::None;
        if (!liquid::pickUp(tx.bx, tx.by, tx.bz, k)) { refuse(); return; }
        playSoundAt(k == liquid::Kind::Lava ? "bucket.fill_lava" : "bucket.fill_water", tx.bx + 0.5f, tx.by + 0.5f, tx.bz + 0.5f, 1.0f, 1.0f);
        giveFilled(sock, addr, s, sel, k, tx.bx, tx.by, tx.bz);
        resendCell(s, tx.bx, tx.by, tx.bz);
        std::cout << "[Bucket] scooped " << filledName(k) << " at (" << tx.bx << ", " << tx.by << ", " << tx.bz << ")\n";
        return;
    }

    const liquid::Kind k = item == kLava ? liquid::Kind::Lava : liquid::Kind::Water;
    if (!protect::guard(s, protect::Action::PlaceBlock, item)) { refuse(); return; }
    int32_t px = tx.bx, py = tx.by, pz = tx.bz;
    if (!liquid::canPlace(k, px, py, pz)) {
        const liquid::Cell clicked = liquid::cellAt(tx.bx, tx.by, tx.bz);
        const bool sameSource = clicked.fluid.kind == k && clicked.fluid.source();
        px = nx; py = ny; pz = nz;
        if (sameSource || !liquid::canPlace(k, px, py, pz)) { refuse(); return; }   // nothing happens, the bucket stays full
    }
    if (!liquid::place(k, px, py, pz)) { refuse(); return; }
    playSoundAt(k == liquid::Kind::Lava ? "bucket.empty_lava" : "bucket.empty_water", px + 0.5f, py + 0.5f, pz + 0.5f, 1.0f, 1.0f);
    emptyHeld(sock, addr, s, sel);
    resendCell(s, px, py, pz);
    if (px != tx.bx || py != tx.by || pz != tx.bz) resendCell(s, tx.bx, tx.by, tx.bz);
    std::cout << "[Bucket] poured " << item << " at (" << px << ", " << py << ", " << pz << ")\n";
}
