#include "ItemStackIO.h"
#include "DataTypeHelper.h"
#include "ItemLookup.h"
#include <cstring>

// minecraft:shield carries an extra "blocking tick" field. Its numeric id changes between
// game versions (387 before 26.60, 358 now), so it is looked up by name instead of hardcoded.
static int32_t shieldItemId() {
    static const int32_t id = itemIdForName("minecraft:shield");
    return id;
}

static void writeUserData(vector<uint8_t>& out, int32_t itemId, const uint8_t* nbt, size_t nbtLen) {
    vector<uint8_t> extra;
    if (nbtLen > 0) {
        writeShort(extra, -1);               // "NBT follows, versioned"
        extra.push_back(1);                  // version 1
        extra.insert(extra.end(), nbt, nbt + nbtLen); // classic little-endian NBT compound
    } else {
        writeShort(extra, 0);                // no NBT
    }
    writeUInt(extra, 0);                     // CanBePlacedOn: count = 0
    writeUInt(extra, 0);                     // CanBreak: count = 0
    if (itemId != 0 && itemId == shieldItemId()) writeUInt64(extra, 0); // minecraft:shield: blocking tick
    writeVarInt(out, (uint32_t)extra.size());
    out.insert(out.end(), extra.begin(), extra.end());
}

void writeItemInstance(vector<uint8_t>& buf, int32_t networkId, uint16_t count, uint32_t aux,
                       int32_t blockRuntimeId, const uint8_t* nbt, size_t nbtLen) {
    writeZigZag32(buf, networkId);
    writeUShort(buf, count);
    writeVarInt(buf, aux);
    writeZigZag32(buf, blockRuntimeId);
    writeUserData(buf, networkId, nbt, nbtLen);
}

void writeEmptyStackDescriptor(vector<uint8_t>& buf) {
    writeShort(buf, 0);      // Id = 0 (invalid/empty item)
    writeUShort(buf, 0);     // Stack size
    writeVarInt(buf, 0);     // Aux
    writeBool(buf, false);   // no net id
    writeVarInt(buf, 0);     // Block Runtime Id
    writeVarInt(buf, 0);     // User Data: empty
}

void writeStackDescriptor(vector<uint8_t>& buf, const ClientState::ItemStackSlot& s) {
    int32_t id = s.count == 0 ? 0 : itemIdForName(s.name);
    if (id == 0) { writeEmptyStackDescriptor(buf); return; }
    writeShort(buf, (int16_t)id);
    writeUShort(buf, s.count);
    writeVarInt(buf, s.aux);
    if (s.stackNetworkId > 0) { writeBool(buf, true); writeZigZag32(buf, s.stackNetworkId); }
    else writeBool(buf, false);
    writeVarInt(buf, (uint32_t)s.blockRuntimeId);
    writeUserData(buf, id, reinterpret_cast<const uint8_t*>(s.nbt.data()), s.nbt.size());
}

static bool endsWith(const string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

uint16_t maxStackSize(const string& full) {
    // Heuristic (this server has no per-item component data): vanilla's unstackable
    // and 16-stack items by exact name / suffix; everything else 64.
    string n = full.rfind("minecraft:", 0) == 0 ? full.substr(10) : full;

    static const char* kOneExact[] = {
        "bow", "crossbow", "shears", "shield", "trident", "elytra", "saddle", "flint_and_steel",
        "fishing_rod", "carrot_on_a_stick", "warped_fungus_on_a_stick", "clock", "compass",
        "recovery_compass", "spyglass", "mace", "brush", "totem_of_undying", "bundle", "filled_map",
        "goat_horn", "cake", "enchanted_book", "written_book", "writable_book", "potion",
        "splash_potion", "lingering_potion", "beetroot_soup", "rabbit_stew",
    };
    for (const char* e : kOneExact) if (n == e) return 1;

    static const char* kOneSuffix[] = {
        "_sword", "_pickaxe", "_axe", "_shovel", "_hoe", "_helmet", "_chestplate", "_leggings", "_boots",
        "_horse_armor", "_wolf_armor", "_boat", "_chest_boat", "_raft", "_chest_raft", "minecart",
        "_bed", "_stew", "_shulker_box", "shulker_box",
    };
    for (const char* e : kOneSuffix) if (endsWith(n, e)) return 1;
    if (n.rfind("music_disc_", 0) == 0) return 1;

    if (n == "bucket") return 16;
    if (endsWith(n, "_bucket")) return 1;   // water/lava/milk/powder_snow/fish buckets

    static const char* kSixteenExact[] = {"ender_pearl", "snowball", "egg", "honey_bottle", "armor_stand"};
    for (const char* e : kSixteenExact) if (n == e) return 16;
    if (endsWith(n, "_sign") || endsWith(n, "_banner") || n == "banner") return 16;
    return 64;
}

bool sameItem(const ClientState::ItemStackSlot& a, const ClientState::ItemStackSlot& b) {
    return a.name == b.name && a.aux == b.aux && a.blockRuntimeId == b.blockRuntimeId && a.nbt == b.nbt;
}

void clearSlot(ClientState::ItemStackSlot& s) {
    s.name.clear(); s.count = 0; s.aux = 0; s.blockRuntimeId = 0; s.nbt.clear();
}
