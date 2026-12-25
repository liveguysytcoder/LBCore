#include "CraftingDataPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "ItemLookup.h"
#include "ItemStackIO.h"
#include "../Server/Crafting.h"
#include "../Server/Potions.h"
#include <atomic>
#include <cstring>
#include <iostream>

using namespace std;

namespace {
// 3 = everything (with the brewing mixes), 2 = crafting, stonecutter, smithing, 1 = crafting + stonecutter only, 0 = no recipes. Each time a client reports
// the packet as malformed the server steps down one level, so a wrong guess about one part never costs the parts that work.
std::atomic<int> g_stage{3};

// A stable 16 byte id per recipe, from its name (the client only needs it to be unique).
void writeUuid(vector<uint8_t>& p, const string& id) {
    uint64_t a = 1469598103934665603ULL, b = 1099511628211ULL ^ 0x9E3779B97F4A7C15ULL;
    for (unsigned char c : id) { a = (a ^ c) * 1099511628211ULL; b = (b + c) * 6364136223846793005ULL + 1442695040888963407ULL; }
    for (int i = 0; i < 8; i++) p.push_back(uint8_t(a >> (i * 8)));
    for (int i = 0; i < 8; i++) p.push_back(uint8_t(b >> (i * 8)));
}

// A real UUID as 16 bytes: two little-endian 64-bit halves, the most significant half first. The byte order is not
// verified against a real client; flip it here if the client shows no cartography result.
void writeRealUuid(vector<uint8_t>& p, uint64_t most, uint64_t least) {
    writeUInt64(p, most);
    writeUInt64(p, least);
}

// Array 2 (multi recipes): the cartography table's built-in recipes, UUID + network id.
void writeCartographyRecipes(vector<uint8_t>& p) {
    writeVarInt(p, 4);
    writeRealUuid(p, 0x8B36268C1829483CULL, 0xA0F1993B7156A8F2ULL); writeVarInt(p, 800001);   // zoom out
    writeRealUuid(p, 0x442D85ED82724543ULL, 0xA6F1418F90DED05DULL); writeVarInt(p, 800002);   // clone
    writeRealUuid(p, 0x98C84B38108546BDULL, 0xB1CEDD38C159E6CCULL); writeVarInt(p, 800003);   // locator
    writeRealUuid(p, 0x602234E4CAC14353ULL, 0x8BB7B1EBFF70024BULL); writeVarInt(p, 800004);   // lock
}

// ItemDescriptorWithCount, written like the descriptors this project already reads from real clients
// (ItemStackRequestPacket.cpp skipItemDescriptor): [oneOf variant][type] + payload, then the stack size (u16).
void writeIngredient(vector<uint8_t>& p, const crafting::Ingredient& g) {
    if (g.empty) {
        writeVarInt(p, 0); writeUByte(p, 0);
        writeUShort(p, 0);
        return;
    }
    if (g.isTag) {
        writeVarInt(p, 3); writeUByte(p, 3);
        writeString(p, g.name);
    } else {
        writeVarInt(p, 1); writeUByte(p, 1);
        writeString(p, g.name);
        writeZigZag32(p, g.anyAux ? 32767 : g.aux);
    }
    writeUShort(p, 1);
}

void writeResult(vector<uint8_t>& p, const crafting::Recipe& r) {
    const ClientState::ItemStackSlot out = crafting::recipeResult(r, 1, "");
    writeVarInt(p, 1);                                   // one result
    writeItemInstance(p, itemIdForName(out.name), out.count, out.aux, out.blockRuntimeId,
                      reinterpret_cast<const uint8_t*>(out.nbt.data()), out.nbt.size());
}

void writeCommon(vector<uint8_t>& p, const crafting::Recipe& r, bool shaped) {
    writeResult(p, r);
    writeUuid(p, r.id);
    writeString(p, r.station == 2 ? "stonecutter" : "crafting_table");
    writeZigZag32(p, 0);                                 // priority
    if (shaped) writeBool(p, false);                     // assume symmetry
    writeUByte(p, 1);                                    // unlock requirement: always unlocked
    writeVarInt(p, r.netId);
}

// Array 8 (potion mixes): input id, input data, reagent id, reagent data, output id, output data, all zigzag varint32.
// Array 9 (container mixes): input id, reagent id, output id.
void writeBrewingMixes(vector<uint8_t>& p) {
    static const char* const bottles[] = {"minecraft:potion", "minecraft:splash_potion", "minecraft:lingering_potion"};
    vector<uint8_t> body;
    uint32_t n = 0;
    for (const char* bottle : bottles) {
        const int32_t id = itemIdForName(bottle);
        for (const potions::Mix& m : potions::mixes()) {
            const int32_t reagent = itemIdForName(m.reagent);
            if (id == 0 || reagent == 0) continue;
            for (int32_t v : {id, int32_t(m.from), reagent, int32_t(0), id, int32_t(m.to)}) writeZigZag32(body, v);
            n++;
        }
    }
    writeVarInt(p, n);
    p.insert(p.end(), body.begin(), body.end());
    writeVarInt(p, uint32_t(potions::containers().size()));
    for (const potions::Container& c : potions::containers())
        for (const char* name : {c.from, c.reagent, c.to}) writeZigZag32(p, itemIdForName(name));
}
}  // namespace

namespace crafting {
void writeRecipesPacketBody(vector<uint8_t>& p, bool withSmithing) {
    vector<const Recipe*> shaped, shapeless, smithing;
    for (const Recipe& r : recipes()) {
        if (itemIdForName(r.out) == 0) continue;             // result this game version does not have
        if (r.station == 3) { smithing.push_back(&r); continue; }
        (r.shaped ? shaped : shapeless).push_back(&r);
    }
    writeVarInt(p, uint32_t(shaped.size()));
    for (const Recipe* r : shaped) {
        writeString(p, r->id);
        writeZigZag32(p, r->w);
        writeZigZag32(p, r->h);
        for (const Ingredient& g : r->in) writeIngredient(p, g);
        writeCommon(p, *r, true);
    }
    writeVarInt(p, uint32_t(shapeless.size()));
    for (const Recipe* r : shapeless) {
        writeString(p, r->id);
        writeVarInt(p, uint32_t(r->in.size()));
        for (const Ingredient& g : r->in) writeIngredient(p, g);
        writeCommon(p, *r, false);
    }
    if (g_stage.load() >= 3) writeCartographyRecipes(p);                          // multi
    else writeVarInt(p, 0);
    writeVarInt(p, 0); writeVarInt(p, 0); writeVarInt(p, 0);                       // user data shapeless, chemistry x2
    // Smithing Transform Recipes: id, template, base, addition, result, block, network id.
    const uint32_t n = withSmithing ? uint32_t(smithing.size()) : 0;
    writeVarInt(p, n);
    if (withSmithing) for (const Recipe* r : smithing) {
        writeString(p, r->id);
        for (const Ingredient& g : r->in) writeIngredient(p, g);      // template, base, addition
        const ClientState::ItemStackSlot out = crafting::recipeResult(*r, 1, "");
        writeItemInstance(p, itemIdForName(out.name), out.count, out.aux, out.blockRuntimeId, nullptr, 0);
        writeString(p, "smithing_table");
        writeVarInt(p, r->netId);
    }
}
}  // namespace crafting

void handleCraftingDataViolation() {
    int s = g_stage.load();
    if (s <= 0) return;
    g_stage.store(s - 1);
    cout << "[Crafting] The client rejected the CraftingData layout. "
         << (s == 3 ? "[Brewing] The potion mixes and [Cartography] the multi recipes are no longer sent" : s == 2 ? "The smithing table recipes are no longer sent" : "Recipes are no longer sent")
         << " until the server restarts (players can still join). Please send this log; the layout is in CraftingDataPacket.cpp.\n";
}

void sendCraftingData(int /*sock*/, sockaddr_in /*clientAddr*/, ClientState& state) {
    // CraftingData (52): 11 separately typed arrays + "clear recipes" (see the git history of this file for how that
    // layout was established). Array 0 = shaped recipes, 1 = shapeless recipes; the rest stay empty.
    const bool withRecipes = crafting::enabled() && g_stage.load() >= 1;
    vector<uint8_t> packet;
    writeVarInt(packet, 52);
    if (withRecipes) {
        crafting::writeRecipesPacketBody(packet, g_stage.load() >= 2);     // arrays 0 .. 6
        writeVarInt(packet, 0);                                             // smithing trim
        if (g_stage.load() >= 3) writeBrewingMixes(packet);                 // potion mixes, container mixes
        else { writeVarInt(packet, 0); writeVarInt(packet, 0); }
        writeVarInt(packet, 0);                                             // material reducers
    } else {
        for (int i = 0; i <= 10; i++) writeVarInt(packet, 0);
    }
    writeBool(packet, false);                              // Clear Recipes
    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent CraftingData" << (withRecipes ? " with recipes" : " (empty)") << "\n";
}
