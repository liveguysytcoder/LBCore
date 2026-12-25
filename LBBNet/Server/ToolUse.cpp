#include "ToolUse.h"
#include "Protection.h"
#include "ToolRules.h"
#include "../Packets/BlockHash.h"
#include "../Packets/BlockSounds.h"
#include "../Packets/Equipment.h"
#include "../Packets/GameMode.h"
#include "../Packets/InventoryContentPacket.h"
#include "../Packets/ItemLookup.h"
#include "../Packets/PlayerInventory.h"
#include "../Packets/ReachCheck.h"
#include "../Packets/UpdateBlockBroadcast.h"
#include "../World/ItemEntities.h"
#include "../World/WorldEdits.h"
#include "../../LBNet/Server/Server.h"
#include <cstring>
#include <iostream>
#include <random>

using namespace std;

namespace tooluse {
namespace {

uint8_t selected(const ClientState& s) { return s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0; }

int roll(int n) {
    static thread_local mt19937 rng{random_device{}()};
    return n <= 1 ? 0 : uniform_int_distribution<int>(0, n - 1)(rng);
}

void sendHeld(ClientState& s) {
    const uint8_t sel = selected(s);
    sendInventorySlot(serverSocket, s.addr, s, InventoryWindowId::Inventory, sel, s.mainInventory[sel]);
}

bool ends(const string& s, const char* suf) { const size_t n = strlen(suf); return s.size() >= n && s.compare(s.size() - n, n, suf) == 0; }

struct Change {
    string name;                  // empty: nothing to do
    int32_t hash = 0;
    bool needsAir = false;        // only from the side or above, with air over the block
    const char* sound = "";
    const char* drop = nullptr;
};

int32_t axisHash(const string& name, const char* axis) {
    return computeBlockHash(name, {{"pillar_axis", BlockStateValue::ofString(axis)}});
}

Change changeFor(toolrules::Kind kind, const string& block, int32_t oldHash) {
    Change c;
    const bool turf = block == "minecraft:grass_block" || block == "minecraft:dirt";
    if (kind == toolrules::Kind::Hoe) {
        if (turf || block == "minecraft:grass_path") {
            c.name = "minecraft:farmland";
            c.hash = computeBlockHash(c.name, {{"moisturized_amount", BlockStateValue::ofInt(0)}});
            c.needsAir = true;
        } else if (block == "minecraft:coarse_dirt" || block == "minecraft:dirt_with_roots") {
            c.name = "minecraft:dirt";
            c.hash = defaultBlockHash(c.name);
            c.needsAir = block == "minecraft:coarse_dirt";
            if (block == "minecraft:dirt_with_roots") c.drop = "minecraft:hanging_roots";
        }
        c.sound = "use.gravel";
    } else if (kind == toolrules::Kind::Shovel) {
        if (turf || block == "minecraft:coarse_dirt" || block == "minecraft:dirt_with_roots" || block == "minecraft:mycelium" ||
            block == "minecraft:podzol") {
            c.name = "minecraft:grass_path";
            c.hash = defaultBlockHash(c.name);
            c.needsAir = true;
        }
        c.sound = "use.grass";
    } else if (kind == toolrules::Kind::Axe) {
        const bool log = ends(block, "_log") || ends(block, "_wood") || ends(block, "_stem") || ends(block, "_hyphae") ||
                         block == "minecraft:bamboo_block";
        if (log && block.rfind("minecraft:", 0) == 0 && block.rfind("minecraft:stripped_", 0) != 0) {
            const string stripped = "minecraft:stripped_" + block.substr(10);
            if (itemIdForName(stripped) != 0) {                 // mushroom and crop stems have no stripped form
                const char* axis = nullptr;
                for (const char* a : {"y", "x", "z"}) if (axisHash(block, a) == oldHash) { axis = a; break; }
                if (!axis) { cout << "[Tools] unknown state of " << block << " (hash " << oldHash << "): stripped upright\n"; axis = "y"; }
                c.name = stripped;
                c.hash = axisHash(stripped, axis);
            }
        }
        c.sound = "use.wood";
    }
    return c;
}

}  // namespace

void wearHeld(ClientState& s, int amount) {
    if (amount <= 0 || gm::isCreative(s.gameMode)) return;
    ClientState::ItemStackSlot& held = s.mainInventory[selected(s)];
    if (held.count == 0) return;
    const string name = held.name, nbt = held.nbt;
    const bool broke = toolrules::applyWear(held, amount, roll);
    if (!broke && held.nbt == nbt) return;                       // Unbreaking saved it, or it does not wear
    if (!broke) held.stackNetworkId = s.nextStackNetworkId++;
    sendHeld(s);
    if (broke) {
        cout << "[Tools] " << s.displayName << "'s " << name << " broke\n";
        playSoundAt("random.break", s.posX, s.posY - 1.0f, s.posZ, 1.0f, 0.9f);
        broadcastEquipment(s);
    }
}

bool useOnBlock(ClientState& s, const ItemUseTx& tx) {
    const ClientState::ItemStackSlot& held = s.mainInventory[selected(s)];
    if (held.count == 0) return false;
    const toolrules::Kind kind = toolrules::toolInfo(held.name).kind;
    if (kind != toolrules::Kind::Hoe && kind != toolrules::Kind::Axe && kind != toolrules::Kind::Shovel) return false;
    const string block = trueBlockAt(tx.bx, tx.by, tx.bz);
    const Change c = changeFor(kind, block, trueBlockHashAt(tx.bx, tx.by, tx.bz));
    if (c.name.empty()) return false;
    if (c.needsAir && (tx.face == 0 || trueBlockAt(tx.bx, tx.by + 1, tx.bz) != "minecraft:air")) return false;

    const bool allowed = protect::guard(s, protect::Action::UseTool, block);
    if (!allowed || !gm::canBuild(s.gameMode) || !withinReach(s, tx.bx, tx.by, tx.bz)) {
        sendUpdateBlockTo(s, tx.bx, tx.by, tx.bz, trueBlockHashAt(tx.bx, tx.by, tx.bz));   // undo the client's prediction
        sendHeld(s);
        return true;
    }
    recordBlockEdit(tx.bx, tx.by, tx.bz, c.name, c.hash);        // saved with the world like any other edit
    broadcastUpdateBlock(tx.bx, tx.by, tx.bz, c.hash);
    playSoundAt(c.sound, tx.bx + 0.5f, tx.by + 0.5f, tx.bz + 0.5f, 1.0f, 1.0f);
    cout << "[Tools] " << s.displayName << " turned " << block << " into " << c.name << " at (" << tx.bx << ", " << tx.by << ", "
         << tx.bz << ")\n";
    ResolvedItem item;
    if (c.drop && !gm::isCreative(s.gameMode) && resolveItemName(c.drop, 0, item)) {
        ClientState::ItemStackSlot stack;
        stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId; stack.count = 1;
        spawnBlockDrop(stack, tx.bx, tx.by + 1, tx.bz);
    }
    wearHeld(s, 1);
    return true;
}

}  // namespace tooluse
