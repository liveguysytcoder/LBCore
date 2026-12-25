#include "Workbench.h"
#include "../Packets/PlayerInventory.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <random>

using namespace std;
using namespace itemrules;

namespace workbench {

namespace {

string stripPrefix(const string& n) { return n.rfind("minecraft:", 0) == 0 ? n.substr(10) : n; }

int levelIn(const vector<Ench>& v, int id) {
    for (const Ench& e : v) if (e.id == id) return e.lvl;
    return 0;
}

void setLevel(vector<Ench>& v, int id, int lvl) {
    for (Ench& e : v) if (e.id == id) { e.lvl = lvl; return; }
    v.push_back({id, lvl});
}

bool isEnchantedBook(const Slot& s) { return s.count > 0 && s.name == "minecraft:enchanted_book"; }

// The plain item with this name (aux / block id the client needs), keeping nothing else.
bool makePlain(const string& name, Slot& out) {
    ResolvedItem ri;
    if (!resolveItemName(name, 0, ri)) return false;
    out.name = ri.name; out.aux = ri.aux; out.blockRuntimeId = ri.blockRuntimeId; out.nbt.clear();
    return true;
}

}  // namespace

// ===============================================================================================================
// anvil
// ===============================================================================================================
string cleanName(const string& typed) {
    string o;
    for (size_t i = 0; i < typed.size(); i++) {
        const unsigned char c = typed[i];
        if (c < 0x20 || c == 0x7F) continue;
        o += char(c);
    }
    // Cut to 50 characters (not bytes): never in the middle of a UTF-8 sequence.
    size_t chars = 0, i = 0;
    while (i < o.size() && chars < size_t(kMaxNameLength)) {
        const unsigned char c = o[i];
        i += c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        chars++;
    }
    if (i < o.size()) o.resize(min(i, o.size()));
    const size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' ');
    return a == string::npos ? string() : o.substr(a, b - a + 1);
}

string defaultName(const string& item) {
    string n = stripPrefix(item), out;
    bool up = true;
    for (char c : n) {
        if (c == '_') { out += ' '; up = true; continue; }
        out += up ? char(toupper(static_cast<unsigned char>(c))) : c;
        up = false;
    }
    return out;
}

AnvilResult anvil(const Slot& left, const Slot& right, const string& typedName, bool creative) {
    AnvilResult R;
    if (left.count == 0) return R;
    const string newName = cleanName(typedName);

    Slot out = left;
    out.stackNetworkId = 0;
    vector<Ench> map = enchants(left.nbt);
    const int maxD = maxDurability(left.name);
    int dmg = damageOf(left);
    int cost = 0, renameCost = 0, used = 0;
    int baseCost = nbtInt(left.nbt, "RepairCost", 0) + (right.count ? nbtInt(right.nbt, "RepairCost", 0) : 0);
    bool changedEnchants = false;

    if (right.count > 0) {
        const bool rightBook = isEnchantedBook(right) && !enchants(right.nbt).empty();
        if (maxD > 0 && isRepairMaterial(left.name, right.name)) {
            int step = min(dmg, maxD / 4);
            if (step <= 0) return R;
            int n = 0;
            for (; step > 0 && n < int(right.count); n++) {
                dmg -= step;
                cost++;
                step = min(dmg, maxD / 4);
            }
            used = n;
        } else {
            if (!rightBook && (left.name != right.name || maxD <= 0)) return R;
            if (maxD > 0 && !rightBook) {
                const int l = maxD - dmg, i1 = maxD - damageOf(right), j1 = i1 + maxD * 12 / 100, k1 = l + j1;
                int l1 = maxD - k1;
                if (l1 < 0) l1 = 0;
                if (l1 < dmg) { dmg = l1; cost += 2; }
            }
            if (left.name == "minecraft:book" && !enchants(right.nbt).empty()) return R;     // a plain book takes nothing
            bool applied = false, refused = false;
            for (const Ench& e2 : enchants(right.nbt)) {
                const EnchDef* d = enchDef(e2.id);
                if (!d) continue;
                const int cur = levelIn(map, e2.id);
                int lv = cur == e2.lvl ? e2.lvl + 1 : max(e2.lvl, cur);
                bool can = creative || isBook(left.name) || canEnchant(e2.id, left.name);
                for (const Ench& m : map) if (m.id != e2.id && !compatible(m.id, e2.id)) { can = false; cost++; }
                if (!can) { refused = true; continue; }
                applied = true;
                if (lv > d->maxLevel) lv = d->maxLevel;
                setLevel(map, e2.id, lv);
                changedEnchants = true;
                int k3 = anvilMultiplier(*d);
                if (rightBook) k3 = max(1, k3 / 2);
                cost += k3 * lv;
                if (left.count > 1) cost = 40;
            }
            if (refused && !applied) return R;
            used = int(right.count);
        }
    }

    // Rename. The screen pre-fills the item's own name; that is not a rename.
    const string current = customName(left.nbt);
    if (newName.empty()) {
        if (!current.empty()) { renameCost = 1; cost += 1; setCustomName(out.nbt, ""); }
    } else if (newName != (current.empty() ? defaultName(left.name) : current)) {
        renameCost = 1; cost += 1; setCustomName(out.nbt, newName);
    }

    int total = baseCost + cost;
    if (cost <= 0) return R;                                         // nothing would change
    if (renameCost == cost && renameCost > 0 && total >= 40) total = 39;     // a rename alone is never "too expensive"
    if (total >= 40 && !creative) { R.tooExpensive = true; return R; }

    int k2 = nbtInt(left.nbt, "RepairCost", 0);
    if (right.count && k2 < nbtInt(right.nbt, "RepairCost", 0)) k2 = nbtInt(right.nbt, "RepairCost", 0);
    if (renameCost != cost || renameCost == 0) k2 = k2 > (1 << 29) ? (1 << 30) : k2 * 2 + 1;
    setNbtInt(out.nbt, "RepairCost", k2);
    setDamage(out, dmg);
    if (changedEnchants) setEnchants(out.nbt, map);

    R.ok = true;
    R.result = out;
    R.levelCost = creative ? 0 : total;
    R.rightUsed = used;
    return R;
}

// ===============================================================================================================
// grindstone
// ===============================================================================================================
GrindResult grindstone(const Slot& a, const Slot& b, unsigned roll) {
    GrindResult R;
    if (a.count == 0 && b.count == 0) return R;
    if (a.count > 1 || b.count > 1) return R;

    Slot out;
    vector<Ench> all, removed;                  // `removed`: every enchantment of both inputs (the power of the non-curses pays XP)
    bool changed = false;
    if (a.count && b.count) {
        if (a.name != b.name) return R;
        const int maxD = maxDurability(a.name);
        if (maxD <= 0) return R;
        const int combined = (maxD - damageOf(a)) + (maxD - damageOf(b)) + maxD * 5 / 100;
        out = a;
        setDamage(out, max(maxD - combined, 0));
        all = enchants(a.nbt);
        for (const Ench& e : enchants(b.nbt)) {
            const EnchDef* d = enchDef(e.id);
            if (d && d->curse && levelIn(all, e.id) == 0) all.push_back(e);      // curses of both items are kept
        }
        for (const Ench& e : enchants(a.nbt)) removed.push_back(e);
        for (const Ench& e : enchants(b.nbt)) removed.push_back(e);
        changed = true;
    } else {
        out = a.count ? a : b;
        all = enchants(out.nbt);
        removed = all;
    }

    vector<Ench> kept;
    int power = 0;
    for (const Ench& e : removed) { const EnchDef* d = enchDef(e.id); if (d && !d->curse) power += minPower(*d, e.lvl); }
    for (const Ench& e : all) { const EnchDef* d = enchDef(e.id); if (d && d->curse) kept.push_back(e); }
    if (kept.size() != all.size()) changed = true;
    if (nbtInt(out.nbt, "RepairCost", 0) > 0) changed = true;
    setNbtInt(out.nbt, "RepairCost", 0);
    setEnchants(out.nbt, kept);
    if (isEnchantedBook(out) && kept.empty()) { Slot plain; if (makePlain("minecraft:book", plain)) { out.name = plain.name; out.aux = plain.aux; out.blockRuntimeId = plain.blockRuntimeId; out.nbt.clear(); } }
    if (!changed) return R;                      // nothing to take off: no result

    R.ok = true;
    R.result = out;
    R.result.stackNetworkId = 0;
    if (power > 0) {
        const int half = (power + 1) / 2;
        R.xp = half + int(roll % unsigned(half));
    }
    return R;
}

// ===============================================================================================================
// loom
// ===============================================================================================================
namespace {
const char* const kSimplePatterns[] = {"bs", "ts", "ls", "rs", "cs", "ms", "drs", "dls", "ss", "cr", "sc", "ld", "rud", "lud", "rd", "vh", "vhr",
                                       "hh", "hhb", "bl", "br", "tl", "tr", "bt", "tt", "bts", "tts", "mc", "mr", "bo", "cbo", "bri", "gra", "gru"};
struct SpecialPattern { const char* id; const char* item; };
const SpecialPattern kSpecialPatterns[] = {{"flo", "minecraft:flower_banner_pattern"}, {"cre", "minecraft:creeper_banner_pattern"},
                                           {"sku", "minecraft:skull_banner_pattern"}, {"moj", "minecraft:mojang_banner_pattern"},
                                           {"glb", "minecraft:globe_banner_pattern"}, {"pig", "minecraft:piglin_banner_pattern"},
                                           {"flw", "minecraft:flow_banner_pattern"}, {"gus", "minecraft:guster_banner_pattern"}};
}  // namespace

const char* patternItemFor(const string& p) {
    for (const SpecialPattern& s : kSpecialPatterns) if (p == s.id) return s.item;
    return nullptr;
}

bool isKnownPattern(const string& p) {
    for (const char* s : kSimplePatterns) if (p == s) return true;
    return patternItemFor(p) != nullptr;
}

LoomResult loom(const Slot& banner, const Slot& dye, const Slot& patternItem, const string& pattern) {
    LoomResult R;
    if (banner.count == 0 || stripPrefix(banner.name) != "banner") { R.error = "no banner"; return R; }
    if (dye.count == 0 || dyeColor(dye.name) < 0) { R.error = "no dye"; return R; }
    if (!isKnownPattern(pattern)) { R.error = "unknown pattern '" + pattern + "'"; return R; }
    if (const char* need = patternItemFor(pattern)) {
        if (patternItem.count == 0 || patternItem.name != need) { R.error = string("needs ") + need; return R; }
    }
    vector<BannerLayer> layers = bannerLayers(banner.nbt);
    if (layers.size() >= kMaxBannerLayers) { R.error = "banner already has 6 layers"; return R; }
    layers.push_back({dyeColor(dye.name), pattern});
    R.result = banner;
    R.result.count = 1;
    R.result.stackNetworkId = 0;
    setBannerLayers(R.result.nbt, layers);
    R.ok = true;
    return R;
}

// ===============================================================================================================
// enchanting table
// ===============================================================================================================
bool isEnchantable(const Slot& item) {
    if (item.count == 0 || !enchants(item.nbt).empty()) return false;
    return enchantability(item.name) > 0 && (isBook(item.name) ? item.name == "minecraft:book" : itemCategories(item.name) != 0);
}

namespace {

struct Pick { int id, lvl; };

vector<Pick> candidates(const Slot& item, int power) {
    vector<Pick> out;
    const bool book = isBook(item.name);
    for (const EnchDef& d : allEnchants()) {
        if (d.treasure) continue;
        if (!book && !canEnchant(d.id, item.name)) continue;
        for (int lv = d.maxLevel; lv >= 1; lv--)
            if (power >= minPower(d, lv) && power <= maxPower(d, lv)) { out.push_back({d.id, lv}); break; }
    }
    return out;
}

const Pick* weighted(const vector<Pick>& list, mt19937& rng) {
    int total = 0;
    for (const Pick& p : list) total += enchDef(p.id)->weight;
    if (total <= 0) return nullptr;
    int r = int(rng() % unsigned(total));
    for (const Pick& p : list) { r -= enchDef(p.id)->weight; if (r < 0) return &p; }
    return &list.back();
}

vector<Ench> selectEnchants(mt19937& rng, const Slot& item, int level) {
    vector<Ench> out;
    const int k = enchantability(item.name);
    if (k <= 0) return out;
    level += 1 + int(rng() % unsigned(k / 4 + 1)) + int(rng() % unsigned(k / 4 + 1));
    const float f = (float(rng() % 10000) / 10000.0f + float(rng() % 10000) / 10000.0f - 1.0f) * 0.15f;
    level = max(1, int(lround(float(level) * (1.0f + f))));
    vector<Pick> list = candidates(item, level);
    if (list.empty()) return out;
    const Pick* first = weighted(list, rng);
    if (!first) return out;
    Pick last = *first;
    out.push_back({last.id, last.lvl});
    while (int(rng() % 50u) <= level) {
        list.erase(remove_if(list.begin(), list.end(), [&](const Pick& p) { return !compatible(p.id, last.id) || p.id == last.id; }), list.end());
        if (list.empty()) break;
        const Pick* p = weighted(list, rng);
        if (!p) break;
        last = *p;
        out.push_back({last.id, last.lvl});
        level /= 2;
    }
    return out;
}

string galactic(mt19937& rng) {
    static const char* const kWords[] = {"the", "elder", "scrolls", "klaatu", "berata", "niktu", "xyzzy", "bless", "curse", "light", "darkness",
                                         "fire", "air", "earth", "water", "hot", "dry", "cold", "wet", "ignite", "snuff", "embiggen", "twist",
                                         "shorten", "stretch", "fiddle", "destroy", "imbue", "galvanize", "enchant", "free", "limited", "range",
                                         "of", "towards", "inside", "sphere", "cube", "self", "other", "ball", "mental", "physical", "grow",
                                         "shrink", "demon", "elemental", "spirit", "animal", "creature", "beast", "humanoid", "undead", "fresh",
                                         "stale"};
    const size_t n = sizeof(kWords) / sizeof(kWords[0]);
    string s;
    const int words = 2 + int(rng() % 2u);
    for (int i = 0; i < words; i++) { if (i) s += ' '; s += kWords[rng() % n]; }
    return s;
}

}  // namespace

vector<EnchantOption> enchantOptions(const Slot& item, int bookshelves, uint32_t seed) {
    vector<EnchantOption> out;
    if (!isEnchantable(item)) return out;
    const int shelves = max(0, min(bookshelves, 15));
    mt19937 rng(seed);
    const int base = int(rng() % 8u) + 1 + (shelves >> 1) + int(rng() % unsigned(shelves + 1));
    const int costs[3] = {max(base / 3, 1), base * 2 / 3 + 1, max(base, shelves * 2)};
    for (int slot = 0; slot < 3; slot++) {
        if (costs[slot] < slot + 1) continue;
        mt19937 pick(seed + uint32_t(slot));
        EnchantOption o;
        o.slot = slot;
        o.cost = costs[slot];
        o.enchants = selectEnchants(pick, item, costs[slot]);
        if (o.enchants.empty()) continue;
        o.name = galactic(pick);
        out.push_back(std::move(o));
    }
    return out;
}

Slot enchanted(const Slot& item, const vector<Ench>& list) {
    Slot out = item;
    out.stackNetworkId = 0;
    if (item.name == "minecraft:book") {
        Slot plain;
        if (makePlain("minecraft:enchanted_book", plain)) { out.name = plain.name; out.aux = plain.aux; out.blockRuntimeId = plain.blockRuntimeId; }
    }
    setEnchants(out.nbt, list);
    return out;
}

}  // namespace workbench
