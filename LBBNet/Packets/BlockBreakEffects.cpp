#include "BlockBreakEffects.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "../../LBNet/Server/Server.h"
#include "../World/WorldEdits.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
// LevelEvent ids. 3600-3602 and 2001 are the long-standing values; 3603-3608 are the per-face ParticlesCrackBlock
// events added in protocol 582 (Down, Up, North, South, West, East) -- see the Mojang protocol docs changelog.
constexpr int32_t kEvParticlesDestroyBlock = 2001;
constexpr int32_t kEvStartBlockCracking    = 3600;
constexpr int32_t kEvStopBlockCracking     = 3601;
constexpr int32_t kEvUpdateBlockCracking   = 3602;
constexpr int32_t kEvParticlesCrackBlock0  = 3603;   // + face (0 down, 1 up, 2 north, 3 south, 4 west, 5 east)

void broadcastLevelEvent(int32_t ev, float x, float y, float z, int32_t data) {
    vector<uint8_t> packet;
    writeVarInt(packet, 25);            // LevelEvent
    writeZigZag32(packet, ev);
    writeFloat(packet, x); writeFloat(packet, y); writeFloat(packet, z);
    writeZigZag32(packet, data);
    forEachViewer([&](ClientState& c) {
        if (!c.spawned) return;
        queueGamePacket(c, packet);
        flushGamePackets(serverSocket, c.addr, c);
    });
}

string bare(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool has(const string& s, const char* part) { return s.find(part) != string::npos; }

enum ToolClass { T_NONE, T_PICK, T_AXE, T_SHOVEL };

// hardness < 0 = unbreakable. `needsTool` = bare hands are 5x slower and drop nothing (stone, ores, metal...).
void blockInfo(const string& s, float& hardness, ToolClass& cls, bool& needsTool) {
    hardness = 1.5f; cls = T_NONE; needsTool = false;
    auto is = [&](const char* n) { return s == n; };

    if (is("bedrock") || is("barrier") || has(s, "command_block") || is("structure_block") || is("jigsaw") ||
        is("end_portal_frame") || is("reinforced_deepslate")) { hardness = -1; return; }
    if (is("air") || is("water") || is("flowing_water") || is("lava") || is("flowing_lava")) { hardness = 0; return; }

    // instant-break plants / small things
    static const char* instant[] = {"short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "double_plant", "deadbush", "dead_bush",
        "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose",
        "torchflower", "yellow_flower", "red_flower", "sunflower", "lilac", "rose_bush", "peony", "pink_petals", "brown_mushroom",
        "red_mushroom", "sugar_cane", "reeds", "redstone_wire", "tripwire", "wheat", "carrots", "potatoes", "beetroot", "nether_wart",
        "seagrass", "sweet_berry_bush", "bamboo_sapling", "tnt", "fire", "torch", "soul_torch", "redstone_torch", "unlit_redstone_torch",
        "repeater", "comparator", "hanging_roots", "short_dry_grass", "tall_dry_grass", "bush", "firefly_bush", "wildflowers"};
    for (const char* e : instant) if (s == e) { hardness = 0; return; }
    if (has(s, "sapling") || has(s, "tulip") || has(s, "_torch") || has(s, "propagule")) { hardness = 0; return; }

    if (has(s, "carpet"))        { hardness = 0.1f; return; }
    if (has(s, "leaves"))        { hardness = 0.2f; return; }
    if (is("glass") || has(s, "stained_glass") || has(s, "glass_pane") || is("glowstone") || is("sea_lantern") || is("beacon")) { hardness = 0.3f; return; }
    if (has(s, "wool"))          { hardness = 0.8f; return; }
    if (is("snow_layer"))        { hardness = 0.1f; cls = T_SHOVEL; return; }
    if (is("snow") )             { hardness = 0.2f; cls = T_SHOVEL; return; }
    if (has(s, "ice"))           { hardness = 0.5f; cls = T_PICK; return; }
    if (is("sand") || is("red_sand") || is("gravel") || is("dirt") || is("coarse_dirt") || is("grass_block") || is("grass") ||
        is("podzol") || is("mycelium") || is("rooted_dirt") || is("dirt_with_roots") || is("farmland") || is("mud") || is("clay") ||
        is("soul_sand") || is("soul_soil") || is("moss_block") || has(s, "concrete_powder")) {
        hardness = (is("sand") || is("red_sand") || is("dirt") || is("coarse_dirt") || is("grass_block") || is("podzol") || is("rooted_dirt") ||
                    is("dirt_with_roots") || is("mud") || is("soul_sand") || is("soul_soil")) ? 0.5f
                 : (is("gravel") || is("clay") || is("mycelium") || is("farmland") || is("grass")) ? 0.6f : 0.1f;
        cls = T_SHOVEL; return;
    }
    if (is("netherrack") || is("basalt") || has(s, "blackstone")) { hardness = 0.4f; cls = T_PICK; needsTool = true; return; }
    if (has(s, "_log") || has(s, "_wood") || has(s, "planks") || has(s, "stripped_") || has(s, "_stem") || is("log") || is("log2") ||
        has(s, "fence") || has(s, "_door") || has(s, "trapdoor") || has(s, "_sign") || is("bookshelf") || is("crafting_table") ||
        is("chest") || is("trapped_chest") || is("barrel") || is("jukebox") || is("noteblock") || has(s, "wooden_slab") || (has(s, "_slab") && has(s, "wood"))) {
        hardness = is("bookshelf") ? 1.5f : (is("crafting_table") || is("chest") || is("trapped_chest")) ? 2.5f : 2.0f;
        cls = T_AXE; return;
    }
    if (is("pumpkin") || is("melon_block") || is("melon") || has(s, "carved_pumpkin")) { hardness = 1.0f; cls = T_AXE; return; }
    if (is("hay_block")) { hardness = 0.5f; return; }
    if (is("cactus"))    { hardness = 0.4f; return; }
    if (is("sponge") || is("wet_sponge")) { hardness = 0.6f; return; }
    if (is("obsidian") || is("crying_obsidian") || is("respawn_anchor")) { hardness = 50.0f; cls = T_PICK; needsTool = true; return; }
    if (has(s, "deepslate") && has(s, "ore")) { hardness = 4.5f; cls = T_PICK; needsTool = true; return; }
    if (has(s, "_ore") || has(s, "ancient_debris")) { hardness = 3.0f; cls = T_PICK; needsTool = true; return; }
    if (is("iron_block") || is("gold_block") || is("diamond_block") || is("emerald_block") || is("lapis_block") || is("redstone_block") ||
        is("copper_block") || has(s, "iron_door") || is("anvil") || is("furnace") || is("lit_furnace") || is("blast_furnace") || is("smoker")) {
        hardness = (is("furnace") || is("lit_furnace") || is("blast_furnace") || is("smoker")) ? 3.5f : 5.0f;
        cls = T_PICK; needsTool = true; return;
    }
    if (has(s, "deepslate")) { hardness = 3.0f; cls = T_PICK; needsTool = true; return; }
    if (is("stone") || is("granite") || is("diorite") || is("andesite") || is("stonebrick") || is("stone_bricks") || has(s, "polished") ||
        has(s, "smooth_stone") || is("sandstone") || has(s, "sandstone") || is("brick_block") || is("bricks") || has(s, "terracotta") ||
        is("hardened_clay") || has(s, "stained_hardened_clay") || has(s, "concrete") || is("cobblestone") || has(s, "mossy_") ||
        has(s, "stone_slab") || has(s, "stairs") || has(s, "_wall") || is("end_stone") || has(s, "prismarine") || has(s, "quartz") ||
        is("purpur_block") || has(s, "calcite") || has(s, "tuff") || has(s, "dripstone")) {
        if (is("cobblestone") || has(s, "mossy_cobble") || has(s, "concrete")) hardness = 2.0f;
        else if (has(s, "terracotta") || is("hardened_clay") || has(s, "stained_hardened_clay")) hardness = 1.25f;
        else if (has(s, "sandstone")) hardness = 0.8f;
        else hardness = 1.5f;
        cls = T_PICK; needsTool = true; return;
    }
    // unknown block: stone-like default, any tool
}

float tierSpeed(const string& item, ToolClass cls) {
    const char* kind = cls == T_PICK ? "pickaxe" : cls == T_AXE ? "_axe" : cls == T_SHOVEL ? "shovel" : nullptr;
    if (!kind || item.find(kind) == string::npos) return 1.0f;
    if (has(item, "wooden_")) return 2.0f;
    if (has(item, "stone_"))  return 4.0f;
    if (has(item, "iron_"))   return 6.0f;
    if (has(item, "diamond_")) return 8.0f;
    if (has(item, "netherite_")) return 9.0f;
    if (has(item, "golden_")) return 12.0f;
    return 1.0f;
}
}  // namespace

int32_t estimateBreakTicks(const string& blockName, const string& heldItem) {
    float hardness; ToolClass cls; bool needsTool;
    blockInfo(bare(blockName), hardness, cls, needsTool);
    if (hardness < 0) return 1000000;                 // unbreakable
    if (hardness == 0) return 1;                      // instant
    const float speed = tierSpeed(bare(heldItem), cls);
    const bool correct = speed > 1.0f;
    const float perHardness = (needsTool && !correct) ? 5.0f : 1.5f;     // seconds per hardness point at speed 1
    const float ticks = hardness * perHardness * 20.0f / speed;
    return std::max<int32_t>(1, (int32_t)std::ceil(ticks));
}

static int32_t crackRate(const string& block, const string& held) {
    return 65535 / std::max<int32_t>(1, estimateBreakTicks(block, held));
}

static string heldItemName(ClientState& s) {
    const uint8_t sel = s.selectedHotbarSlot < 9 ? s.selectedHotbarSlot : 0;
    return s.mainInventory[sel].count ? s.mainInventory[sel].name : string();
}

void blockBreakStartEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z) {
    const string block = trueBlockAt(x, y, z);
    broadcastLevelEvent(kEvStartBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, crackRate(block, heldItemName(breaker)));
}

void blockBreakContinueEffects(ClientState& breaker, int32_t x, int32_t y, int32_t z, int32_t face) {
    const string block = trueBlockAt(x, y, z);
    const int32_t f = (face >= 0 && face <= 5) ? face : 1;
    broadcastLevelEvent(kEvParticlesCrackBlock0 + f, x + 0.5f, y + 0.5f, z + 0.5f, trueBlockHashAt(x, y, z));
    broadcastLevelEvent(kEvUpdateBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, crackRate(block, heldItemName(breaker)));
}

void blockBreakStopEffects(int32_t x, int32_t y, int32_t z) {
    broadcastLevelEvent(kEvStopBlockCracking, x + 0.5f, y + 0.5f, z + 0.5f, 0);
}

void blockBreakDestroyEffects(int32_t x, int32_t y, int32_t z, int32_t blockHash) {
    broadcastLevelEvent(kEvParticlesDestroyBlock, x + 0.5f, y + 0.5f, z + 0.5f, blockHash);
}
