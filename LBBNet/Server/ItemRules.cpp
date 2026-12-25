#include "ItemRules.h"
#include "../World/NbtTree.h"
#include <algorithm>
#include <cstring>

using namespace std;

namespace itemrules {

namespace {

// ---------------------------------------------------------------------------------------------------------------
// classic little-endian NBT writer for the Tag tree (NbtTree.h reads it, the item stack keeps it as bytes)
// ---------------------------------------------------------------------------------------------------------------
void put(string& o, uint64_t v, int k) { for (int i = 0; i < k; i++) o += char((v >> (8 * i)) & 0xFF); }

void emitPayload(string& o, const Tag& t) {
    switch (t.type) {
        case 1: put(o, uint64_t(t.i), 1); break;
        case 2: put(o, uint64_t(t.i), 2); break;
        case 3: case 5: put(o, uint64_t(t.i), 4); break;
        case 4: case 6: put(o, uint64_t(t.i), 8); break;
        case 7: put(o, uint64_t(t.s.size()), 4); o += t.s; break;
        case 8: put(o, uint64_t(t.s.size()), 2); o += t.s; break;
        case 9: put(o, t.elemType, 1); put(o, uint64_t(t.list.size()), 4); for (const Tag& e : t.list) emitPayload(o, e); break;
        case 11: case 12: put(o, uint64_t(t.list.size()), 4); for (const Tag& e : t.list) emitPayload(o, e); break;
        case 10:
            for (const auto& kv : t.fields) { put(o, kv.second.type, 1); put(o, kv.first.size(), 2); o += kv.first; emitPayload(o, kv.second); }
            put(o, 0, 1);
            break;
        default: break;
    }
}

bool parse(const string& nbt, Tag& root) {
    root = Tag(); root.type = 10;
    if (nbt.empty()) return true;
    size_t off = 0;
    Tag t;
    if (!readNbt(reinterpret_cast<const uint8_t*>(nbt.data()), nbt.size(), off, t) || t.type != 10) return false;
    root = std::move(t);
    return true;
}

string serialize(const Tag& root) {
    if (root.fields.empty()) return string();
    string o;
    put(o, 10, 1); put(o, 0, 2);
    emitPayload(o, root);
    return o;
}

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag text(const string& s) { Tag t; t.type = 8; t.s = s; return t; }

// Edits `nbt` through `fn`. A damaged blob is left alone (nothing is lost by a failed edit).
template <class F> void edit(string& nbt, F fn) {
    Tag root;
    if (!parse(nbt, root)) return;
    fn(root);
    nbt = serialize(root);
}

string stripPrefix(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }
bool endsWith(const string& s, const char* suf) { const size_t n = strlen(suf); return s.size() >= n && s.compare(s.size() - n, n, suf) == 0; }
bool startsWith(const string& s, const char* p) { return s.rfind(p, 0) == 0; }

// ---------------------------------------------------------------------------------------------------------------
// materials
// ---------------------------------------------------------------------------------------------------------------
struct ToolMat { const char* prefix; int durability, enchantability; };
const ToolMat kToolMats[] = {{"wooden_", 59, 15}, {"stone_", 131, 5}, {"iron_", 250, 14}, {"golden_", 32, 22},
                             {"diamond_", 1561, 10}, {"netherite_", 2031, 15}, {"copper_", 190, 13}};
struct ArmorMat { const char* prefix; int d[4]; int enchantability; };       // helmet, chestplate, leggings, boots
const ArmorMat kArmorMats[] = {{"leather_", {55, 80, 75, 65}, 15}, {"chainmail_", {165, 240, 225, 195}, 12},
                               {"iron_", {165, 240, 225, 195}, 9}, {"golden_", {77, 112, 105, 91}, 25},
                               {"diamond_", {363, 528, 495, 429}, 10}, {"netherite_", {407, 592, 555, 481}, 15},
                               {"copper_", {121, 176, 165, 143}, 8}};
const char* const kToolKinds[] = {"_sword", "_pickaxe", "_axe", "_shovel", "_hoe", "_spear"};
const char* const kArmorKinds[] = {"_helmet", "_chestplate", "_leggings", "_boots"};

const ToolMat* toolMat(const string& n, int* kindOut = nullptr) {
    for (int k = 0; k < 6; k++) if (endsWith(n, kToolKinds[k]))
        for (const ToolMat& m : kToolMats) if (startsWith(n, m.prefix)) { if (kindOut) *kindOut = k; return &m; }
    return nullptr;
}
const ArmorMat* armorMat(const string& n, int* pieceOut = nullptr) {
    for (int k = 0; k < 4; k++) if (endsWith(n, kArmorKinds[k]))
        for (const ArmorMat& m : kArmorMats) if (startsWith(n, m.prefix)) { if (pieceOut) *pieceOut = k; return &m; }
    return nullptr;
}

const char* const kColors[16] = {"black", "red", "green", "brown", "blue", "purple", "cyan", "light_gray", "gray", "pink", "lime",
                                 "yellow", "light_blue", "magenta", "orange", "white"};

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// item NBT
// ---------------------------------------------------------------------------------------------------------------
int nbtInt(const string& nbt, const char* key, int def) {
    Tag root;
    if (!parse(nbt, root)) return def;
    const Tag* t = root.get(key);
    return t && t->type >= 1 && t->type <= 4 ? int(t->i) : def;
}

void setNbtInt(string& nbt, const char* key, int value) {
    edit(nbt, [&](Tag& r) { if (value == 0 && string(key) != "Damage") r.fields.erase(key); else r.fields[key] = num(3, value); });
}

int64_t nbtLong(const string& nbt, const char* key, int64_t def) {
    Tag root;
    if (!parse(nbt, root)) return def;
    const Tag* t = root.get(key);
    return t && t->type >= 1 && t->type <= 4 ? t->i : def;
}

void setNbtLong(string& nbt, const char* key, int64_t value) {
    edit(nbt, [&](Tag& r) { if (value == 0) r.fields.erase(key); else r.fields[key] = num(4, value); });
}

string customName(const string& nbt) {
    Tag root;
    if (!parse(nbt, root)) return string();
    const Tag* d = root.get("display");
    const Tag* n = d ? d->get("Name") : nullptr;
    return n && n->type == 8 ? n->s : string();
}

void setCustomName(string& nbt, const string& name) {
    edit(nbt, [&](Tag& r) {
        if (name.empty()) {
            auto it = r.fields.find("display");
            if (it != r.fields.end()) { it->second.fields.erase("Name"); if (it->second.fields.empty()) r.fields.erase(it); }
        } else {
            Tag& d = r.fields["display"];
            d.type = 10;
            d.fields["Name"] = text(name);
        }
    });
}

vector<Ench> enchants(const string& nbt) {
    vector<Ench> out;
    Tag root;
    if (!parse(nbt, root)) return out;
    const Tag* l = root.get("ench");
    if (!l || l->type != 9) return out;
    for (const Tag& e : l->list) {
        const Tag* id = e.get("id"); const Tag* lv = e.get("lvl");
        if (id && lv) out.push_back({int(id->i), int(lv->i)});
    }
    return out;
}

void setEnchants(string& nbt, const vector<Ench>& list) {
    edit(nbt, [&](Tag& r) {
        if (list.empty()) { r.fields.erase("ench"); return; }
        Tag l; l.type = 9; l.elemType = 10;
        for (const Ench& e : list) {
            Tag c; c.type = 10;
            c.fields["id"] = num(2, e.id);
            c.fields["lvl"] = num(2, e.lvl);
            l.list.push_back(std::move(c));
        }
        r.fields["ench"] = std::move(l);
    });
}

vector<BannerLayer> bannerLayers(const string& nbt) {
    vector<BannerLayer> out;
    Tag root;
    if (!parse(nbt, root)) return out;
    const Tag* l = root.get("Patterns");
    if (!l || l->type != 9) return out;
    for (const Tag& e : l->list) {
        const Tag* c = e.get("Color"); const Tag* p = e.get("Pattern");
        if (c && p) out.push_back({int(c->i), p->s});
    }
    return out;
}

void setBannerLayers(string& nbt, const vector<BannerLayer>& layers) {
    edit(nbt, [&](Tag& r) {
        if (layers.empty()) { r.fields.erase("Patterns"); return; }
        Tag l; l.type = 9; l.elemType = 10;
        for (const BannerLayer& b : layers) {
            Tag c; c.type = 10;
            c.fields["Color"] = num(3, b.color);
            c.fields["Pattern"] = text(b.pattern);
            l.list.push_back(std::move(c));
        }
        r.fields["Patterns"] = std::move(l);
        // A banner always carries its Type (0 normal); keep an existing one, add the default if there is none.
        if (!r.get("Type")) r.fields["Type"] = num(3, 0);
    });
}

bool chargedItem(const string& nbt, string& name, int& aux) {
    Tag root;
    if (!parse(nbt, root)) return false;
    const Tag* c = root.get("chargedItem");
    const Tag* n = c && c->type == 10 ? c->get("Name") : nullptr;
    if (!n || n->type != 8 || n->s.empty()) return false;
    const Tag* d = c->get("Damage");
    name = n->s;
    aux = d && d->type >= 1 && d->type <= 4 ? int(d->i) : 0;
    return true;
}

void setChargedItem(string& nbt, const string& name, int aux) {
    edit(nbt, [&](Tag& r) {
        Tag c; c.type = 10;
        c.fields["Name"] = text(name);
        c.fields["Damage"] = num(2, aux);
        c.fields["Count"] = num(1, 1);
        c.fields["WasPickedUp"] = num(1, 0);
        r.fields["chargedItem"] = std::move(c);
    });
}

void clearChargedItem(string& nbt) {
    edit(nbt, [](Tag& r) { r.fields.erase("chargedItem"); });
}

// ---------------------------------------------------------------------------------------------------------------
// durability
// ---------------------------------------------------------------------------------------------------------------
int maxDurability(const string& item) {
    const string n = stripPrefix(item);
    if (const ToolMat* m = toolMat(n)) return m->durability;
    int piece = 0;
    if (const ArmorMat* a = armorMat(n, &piece)) return a->d[piece];
    if (n == "turtle_helmet") return 275;
    static const struct { const char* name; int d; } kOther[] = {
        {"bow", 384}, {"crossbow", 465}, {"trident", 250}, {"shield", 336}, {"elytra", 432}, {"fishing_rod", 64},
        {"flint_and_steel", 64}, {"shears", 238}, {"carrot_on_a_stick", 25}, {"warped_fungus_on_a_stick", 100},
        {"brush", 64}, {"mace", 500}, {"wolf_armor", 64}};
    for (const auto& o : kOther) if (n == o.name) return o.d;
    return 0;
}

int damageOf(const Slot& s) { return std::max(0, nbtInt(s.nbt, "Damage", 0)); }

void setDamage(Slot& s, int damage) {
    if (damage <= 0) edit(s.nbt, [](Tag& r) { r.fields.erase("Damage"); });
    else setNbtInt(s.nbt, "Damage", damage);
}

bool isRepairMaterial(const string& itemRaw, const string& materialRaw) {
    const string item = stripPrefix(itemRaw), mat = stripPrefix(materialRaw);
    auto planks = [&] { return endsWith(mat, "_planks"); };
    if (const ToolMat* m = toolMat(item)) {
        const string p = m->prefix;
        if (p == "wooden_") return planks();
        if (p == "stone_") return mat == "cobblestone" || mat == "cobbled_deepslate" || mat == "blackstone";
        if (p == "iron_") return mat == "iron_ingot";
        if (p == "golden_") return mat == "gold_ingot";
        if (p == "diamond_") return mat == "diamond";
        if (p == "netherite_") return mat == "netherite_ingot";
        if (p == "copper_") return mat == "copper_ingot";
    }
    if (const ArmorMat* a = armorMat(item)) {
        const string p = a->prefix;
        if (p == "leather_") return mat == "leather";
        if (p == "chainmail_" || p == "iron_") return mat == "iron_ingot";
        if (p == "golden_") return mat == "gold_ingot";
        if (p == "diamond_") return mat == "diamond";
        if (p == "netherite_") return mat == "netherite_ingot";
        if (p == "copper_") return mat == "copper_ingot";
    }
    if (item == "turtle_helmet") return mat == "turtle_scute" || mat == "scute";
    if (item == "elytra") return mat == "phantom_membrane";
    if (item == "shield") return planks();
    if (item == "wolf_armor") return mat == "armadillo_scute";
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// enchantments
// ---------------------------------------------------------------------------------------------------------------
const vector<EnchDef>& allEnchants() {
    // id, name, max level, weight, items, treasure, minBase, minPer, maxAdd, maxFixed, curse
    static const vector<EnchDef> t = {
        {0, "protection", 4, 10, kArmor, false, 1, 11, 11, 0, false},
        {1, "fire_protection", 4, 5, kArmor, false, 10, 8, 8, 0, false},
        {2, "feather_falling", 4, 5, kFeet, false, 5, 6, 6, 0, false},
        {3, "blast_protection", 4, 2, kArmor, false, 5, 8, 8, 0, false},
        {4, "projectile_protection", 4, 5, kArmor, false, 3, 6, 6, 0, false},
        {5, "thorns", 3, 1, kArmor, false, 10, 20, 50, 0, false},
        {6, "respiration", 3, 2, kHead, false, 10, 10, 30, 0, false},
        {7, "depth_strider", 3, 2, kFeet, false, 10, 10, 15, 0, false},
        {8, "aqua_affinity", 1, 2, kHead, false, 1, 0, 0, 41, false},
        {9, "sharpness", 5, 10, kSword | kAxe, false, 1, 11, 20, 0, false},
        {10, "smite", 5, 5, kSword | kAxe | kMace, false, 5, 8, 20, 0, false},
        {11, "bane_of_arthropods", 5, 5, kSword | kAxe | kMace, false, 5, 8, 20, 0, false},
        {12, "knockback", 2, 5, kSword, false, 5, 20, 50, 0, false},
        {13, "fire_aspect", 2, 2, kSword | kMace, false, 10, 20, 50, 0, false},
        {14, "looting", 3, 2, kSword, false, 15, 9, 50, 0, false},
        {15, "efficiency", 5, 10, kDigger | kShears, false, 1, 10, 50, 0, false},
        {16, "silk_touch", 1, 1, kDigger, false, 15, 0, 0, 65, false},
        {17, "unbreaking", 3, 5, kAll, false, 5, 8, 50, 0, false},
        {18, "fortune", 3, 2, kDigger, false, 15, 9, 50, 0, false},
        {19, "power", 5, 10, kBow, false, 1, 10, 15, 0, false},
        {20, "punch", 2, 2, kBow, false, 12, 20, 25, 0, false},
        {21, "flame", 1, 2, kBow, false, 20, 0, 0, 50, false},
        {22, "infinity", 1, 1, kBow, false, 20, 0, 0, 50, false},
        {23, "luck_of_the_sea", 3, 2, kRod, false, 15, 9, 50, 0, false},
        {24, "lure", 3, 2, kRod, false, 15, 9, 50, 0, false},
        {25, "frost_walker", 2, 2, kFeet, true, 10, 10, 15, 0, false},
        {26, "mending", 1, 2, kAll, true, 25, 25, 50, 0, false},
        {27, "binding", 1, 1, kArmor | kElytra, true, 25, 0, 0, 50, true},
        {28, "vanishing", 1, 1, kAll, true, 25, 0, 0, 50, true},
        {29, "impaling", 5, 2, kTrident, false, 1, 8, 20, 0, false},
        {30, "riptide", 3, 2, kTrident, false, 17, 7, 0, 50, false},
        {31, "loyalty", 3, 5, kTrident, false, 12, 7, 0, 50, false},
        {32, "channeling", 1, 1, kTrident, false, 25, 0, 0, 50, false},
        {33, "multishot", 1, 2, kCrossbow, false, 20, 0, 0, 50, false},
        {34, "piercing", 4, 10, kCrossbow, false, 1, 10, 0, 50, false},
        {35, "quick_charge", 3, 5, kCrossbow, false, 12, 20, 0, 50, false},
        {36, "soul_speed", 3, 1, kFeet, true, 10, 10, 15, 0, false},
        {37, "swift_sneak", 3, 1, kLegs, true, 25, 25, 50, 0, false},
        {38, "wind_burst", 3, 2, kMace, true, 15, 9, 50, 0, false},
        {39, "density", 5, 5, kMace, false, 5, 8, 20, 0, false},
        {40, "breach", 4, 2, kMace, false, 15, 9, 50, 0, false},
        {41, "lunge", 3, 5, kSpear, true, 5, 8, 20, 0, false},
    };
    return t;
}

const EnchDef* enchDef(int id) {
    const vector<EnchDef>& t = allEnchants();
    return id >= 0 && id < int(t.size()) && t[size_t(id)].id == id ? &t[size_t(id)] : nullptr;
}

int minPower(const EnchDef& d, int lvl) { return d.minBase + (lvl - 1) * d.minPer; }
int maxPower(const EnchDef& d, int lvl) { return d.maxFixed > 0 ? d.maxFixed : minPower(d, lvl) + d.maxAdd; }
int anvilMultiplier(const EnchDef& d) { return d.weight >= 10 ? 1 : d.weight >= 5 ? 2 : d.weight >= 2 ? 4 : 8; }

unsigned itemCategories(const string& itemRaw) {
    const string n = stripPrefix(itemRaw);
    unsigned c = 0;
    for (int k = 0; k < 4; k++) if (endsWith(n, kArmorKinds[k]) && (armorMat(n) || n == "turtle_helmet")) c |= (1u << k);
    if (n == "turtle_helmet") c |= kHead;
    if (toolMat(n)) {
        if (endsWith(n, "_sword")) c |= kSword;
        else if (endsWith(n, "_pickaxe")) c |= kPickaxe;
        else if (endsWith(n, "_axe")) c |= kAxe;
        else if (endsWith(n, "_shovel")) c |= kShovel;
        else if (endsWith(n, "_hoe")) c |= kHoe;
        else if (endsWith(n, "_spear")) c |= kSpear;
    }
    if (n == "bow") c |= kBow; else if (n == "crossbow") c |= kCrossbow; else if (n == "trident") c |= kTrident;
    else if (n == "fishing_rod") c |= kRod; else if (n == "shears") c |= kShears; else if (n == "elytra") c |= kElytra;
    else if (n == "mace") c |= kMace;
    if (maxDurability(n) > 0) c |= kOtherDurable;
    return c;
}

bool isBook(const string& item) { const string n = stripPrefix(item); return n == "book" || n == "enchanted_book"; }

bool canEnchant(int id, const string& item) {
    const EnchDef* d = enchDef(id);
    if (!d) return false;
    const unsigned c = itemCategories(item);
    if (d->slots == kAll) return c != 0;                         // unbreaking, mending, vanishing: anything that wears
    return (d->slots & c & ~unsigned(kOtherDurable)) != 0;
}

bool compatible(int a, int b) {
    if (a == b) return true;
    static const vector<vector<int>> kGroups = {{0, 1, 3, 4}, {9, 10, 11, 39, 40}, {7, 25}, {16, 18}, {22, 26}, {30, 31}, {30, 32}, {33, 34}};
    for (const auto& g : kGroups)
        if (find(g.begin(), g.end(), a) != g.end() && find(g.begin(), g.end(), b) != g.end()) return false;
    return true;
}

int enchantability(const string& itemRaw) {
    const string n = stripPrefix(itemRaw);
    if (const ToolMat* m = toolMat(n)) return m->enchantability;
    if (const ArmorMat* a = armorMat(n)) return a->enchantability;
    if (n == "turtle_helmet") return 9;
    if (n == "bow" || n == "crossbow" || n == "trident" || n == "fishing_rod" || n == "book") return 1;
    if (n == "mace") return 15;
    return 0;
}

int dyeColor(const string& itemRaw) {
    const string n = stripPrefix(itemRaw);
    if (!endsWith(n, "_dye")) return -1;
    const string c = n.substr(0, n.size() - 4);
    for (int i = 0; i < 16; i++) if (c == kColors[i]) return i;
    return -1;
}

const char* const* colorNames() { return kColors; }

}  // namespace itemrules
