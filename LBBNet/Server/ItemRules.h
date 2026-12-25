#pragma once
// ---------------------------------------------------------------------------
// What the workstations need to know about items: the user-data NBT of a stack (durability, repair cost, custom name,
// enchantments, banner layers), how much each tool takes, what repairs it, and the enchantment table of the game.
//
//   * Item NBT is classic little-endian NBT (the form kept in ClientState::ItemStackSlot::nbt). Unknown tags are kept
//     as they are, so editing one value never loses another (a banner's layers, a leather colour, a book's name ...).
//   * Enchantment ids and their highest levels are the ones the game's own creative menu uses (checked against its
//     enchanted books); the cost / weight / compatibility numbers are vanilla's.
//   * Pure functions, no networking: tools/test_workstations.cpp tests them directly.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>
#include "../../LBNet/Server/Clients.h"

namespace itemrules {

typedef ClientState::ItemStackSlot Slot;

// ---- item NBT ----
struct Ench { int id = 0, lvl = 0; };
int nbtInt(const std::string& nbt, const char* key, int def = 0);
void setNbtInt(std::string& nbt, const char* key, int value);       // type int; an all-empty compound becomes "" (no NBT)
int64_t nbtLong(const std::string& nbt, const char* key, int64_t def = 0);
void setNbtLong(std::string& nbt, const char* key, int64_t value);  // type long; 0 removes the tag
std::string customName(const std::string& nbt);
void setCustomName(std::string& nbt, const std::string& name);      // "" removes the name
std::vector<Ench> enchants(const std::string& nbt);                 // the "ench" list, in order
void setEnchants(std::string& nbt, const std::vector<Ench>& list);  // empty list removes the tag
struct BannerLayer { int color = 0; std::string pattern; };
std::vector<BannerLayer> bannerLayers(const std::string& nbt);
void setBannerLayers(std::string& nbt, const std::vector<BannerLayer>& layers);

// A loaded crossbow: the "chargedItem" compound. UNVERIFIED that the client draws it as loaded.
bool chargedItem(const std::string& nbt, std::string& name, int& aux);
void setChargedItem(std::string& nbt, const std::string& name, int aux);
void clearChargedItem(std::string& nbt);

// ---- durability ----
int maxDurability(const std::string& item);                         // 0: the item does not wear
int damageOf(const Slot& s);
void setDamage(Slot& s, int damage);
bool isRepairMaterial(const std::string& item, const std::string& material);

// ---- enchantments ----
enum Cat : unsigned {
    kHead = 1, kChest = 2, kLegs = 4, kFeet = 8, kSword = 16, kAxe = 32, kPickaxe = 64, kShovel = 128, kHoe = 256,
    kBow = 512, kCrossbow = 1024, kTrident = 2048, kRod = 4096, kShears = 8192, kElytra = 16384, kMace = 32768,
    kSpear = 65536, kOtherDurable = 131072,
    kArmor = kHead | kChest | kLegs | kFeet,
    kDigger = kPickaxe | kAxe | kShovel | kHoe,
    kAll = 0xFFFFFFFFu,
};
struct EnchDef {
    int id;
    const char* name;
    int maxLevel, weight;               // weight: 10 common, 5 uncommon, 2 rare, 1 very rare
    unsigned slots;                     // Cat bits it can go on
    bool treasure;                      // not offered by the enchanting table
    int minBase, minPer, maxAdd, maxFixed;      // min power = minBase + (lvl-1)*minPer; max = maxFixed if > 0, else min + maxAdd
    bool curse;
};
const EnchDef* enchDef(int id);
const std::vector<EnchDef>& allEnchants();
unsigned itemCategories(const std::string& item);       // Cat bits of an item (0: not enchantable); durable items also have kOtherDurable
bool canEnchant(int id, const std::string& item);       // table / anvil rules for a normal item (books accept everything: ask isBook first)
bool isBook(const std::string& item);                   // book or enchanted book
bool compatible(int a, int b);
int enchantability(const std::string& item);            // 0: cannot be enchanted at the table
int minPower(const EnchDef& d, int lvl);
int maxPower(const EnchDef& d, int lvl);
int anvilMultiplier(const EnchDef& d);                  // rarity: 1 common, 2 uncommon, 4 rare, 8 very rare

// ---- dyes (banner layers use the same numbers as banner/dye data: 0 black ... 15 white) ----
int dyeColor(const std::string& item);                  // -1: not a dye
const char* const* colorNames();                        // 16 names

}  // namespace itemrules
