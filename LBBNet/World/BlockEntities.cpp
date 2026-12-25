#include "BlockEntities.h"
#include "BlockUpgrade.h"
#include "../Packets/ItemLookup.h"
#include <cstring>
#include <iostream>
#include <set>

using namespace std;

namespace {

void logOnce(const string& what) {
    static set<string> logged;
    if (logged.size() < 200 && logged.insert(what).second) cout << "[BlockEntity] " << what << "\n";
}

Tag num(uint8_t type, int64_t v) { Tag t; t.type = type; t.i = v; return t; }
Tag str(const string& v) { Tag t; t.type = 8; t.s = v; return t; }

int64_t intOf(const Tag& c, const char* key, int64_t fallback = 0) {
    const Tag* t = c.get(key);
    return t && t->type >= 1 && t->type <= 4 ? t->i : fallback;
}
string stringOf(const Tag& c, const char* key) {
    const Tag* t = c.get(key);
    return t && t->type == 8 ? t->s : string();
}

Tag signSide(const string& text, const string& owner, int64_t color, int64_t glow) {
    Tag s;
    s.type = 10;
    s.fields["Text"] = str(text);
    s.fields["FilteredText"] = str("");
    s.fields["TextOwner"] = str(owner);
    s.fields["SignTextColor"] = num(3, color);
    s.fields["IgnoreLighting"] = num(1, glow);
    s.fields["HideGlowOutline"] = num(1, 0);
    s.fields["PersistFormatting"] = num(1, 1);
    return s;
}

// Before 1.19.80 a sign had one side: "Text" (or, earlier still, "Text1".."Text4").
void upgradeSign(Tag& e) {
    if (e.get("FrontText")) return;
    string text = stringOf(e, "Text");
    if (!e.get("Text")) {
        text = stringOf(e, "Text1");
        for (const char* k : {"Text2", "Text3", "Text4"}) text += "\n" + stringOf(e, k);
        while (!text.empty() && text.back() == '\n') text.pop_back();
    }
    const int64_t black = -16777216;
    Tag front = signSide(text, stringOf(e, "TextOwner"), intOf(e, "SignTextColor", black), intOf(e, "IgnoreLighting"));
    for (const char* k : {"Text", "Text1", "Text2", "Text3", "Text4", "TextOwner", "SignTextColor", "IgnoreLighting",
                          "PersistFormatting", "TextIgnoreLegacyBugResolved"})
        e.fields.erase(k);
    e.fields["FrontText"] = std::move(front);
    e.fields["BackText"] = signSide("", "", black, 0);
    e.fields["IsWaxed"] = num(1, 0);
}

void upgradeSkull(Tag& e) {
    const Tag* rot = e.get("Rot"); // 0-15, sixteenths of a turn
    if (e.get("Rotation") || !rot) return;
    const float degrees = float(rot->i & 15) * 22.5f;
    uint32_t bits;
    memcpy(&bits, &degrees, 4);
    e.fields["Rotation"] = num(5, bits);
}

// ---------------------------------------------------------------- items
void le(string& o, uint64_t v, int n) { for (int i = 0; i < n; i++) o += char(v >> (8 * i)); }
void name16(string& o, const string& s) { le(o, s.size() & 0xFFFF, 2); o.append(s, 0, s.size() & 0xFFFF); }

void payload(string& o, const Tag& t) {
    switch (t.type) {
        case 1: le(o, uint64_t(t.i), 1); break;
        case 2: le(o, uint64_t(t.i), 2); break;
        case 3: case 5: le(o, uint64_t(t.i), 4); break;
        case 4: case 6: le(o, uint64_t(t.i), 8); break;
        case 7: le(o, t.s.size(), 4); o += t.s; break;
        case 8: name16(o, t.s); break;
        case 9: o += char(t.elemType); le(o, t.list.size(), 4); for (const auto& e : t.list) payload(o, e); break;
        case 11: case 12: le(o, t.list.size(), 4); for (const auto& e : t.list) payload(o, e); break;
        case 10:
            for (const auto& [k, v] : t.fields) { o += char(v.type); name16(o, k); payload(o, v); }
            o += '\0';
            break;
        default: break;
    }
}

// Item names that used a data value to pick the variant.
string variantName(const string& name, int64_t damage) {
    static const char* dyes[] = {"ink_sac", "red_dye", "green_dye", "cocoa_beans", "lapis_lazuli", "purple_dye", "cyan_dye",
                                 "light_gray_dye", "gray_dye", "pink_dye", "lime_dye", "yellow_dye", "light_blue_dye",
                                 "magenta_dye", "orange_dye", "bone_meal", "black_dye", "brown_dye", "blue_dye", "white_dye"};
    if (name == "minecraft:dye" && damage >= 0 && damage < 20) return string("minecraft:") + dyes[damage];
    if (name == "minecraft:skull") {
        const string s = skullBlockName(damage);
        return s.empty() ? name : s;
    }
    if (name == "minecraft:coal" && damage == 1) return "minecraft:charcoal";
    if (name == "minecraft:sign") return "minecraft:oak_sign";
    return name;
}

bool chestItem(const Tag& e, ChestItem& out) {
    const int64_t count = intOf(e, "Count");
    if (count <= 0) return false;
    string name = stringOf(e, "Name");
    const int64_t damage = intOf(e, "Damage");
    BlockDesc block;
    bool isBlock = false;
    if (const Tag* b = e.get("Block"); b && b->type == 10) {
        block = upgradePaletteEntry(*b);
        isBlock = block.known;
        if (isBlock && !itemIdForName(name)) name = block.name;
    } else if (name.empty()) { // numeric item id (very old saves)
        const int64_t id = intOf(e, "id");
        if (id == 0) return false;
        if (id > 0 && id < 256) {
            block = upgradeLegacyBlock(int(id), int(damage & 15));
            isBlock = block.known;
            if (isBlock) name = block.name;
        }
        if (name.empty()) { logOnce("unsupported numeric item id " + to_string(id) + " in a chest; slot shown empty"); return false; }
    } else {
        if (name.find(':') == string::npos) name = "minecraft:" + name;
        const string variant = variantName(name, damage);
        const bool renamed = variant != name;
        name = variant;
        if (!renamed) { // a block item saved without its block state (wool 14, planks 2, ...)
            Tag entry;
            entry.type = 10;
            entry.fields["name"] = str(name);
            entry.fields["val"] = num(2, damage);
            BlockDesc d = upgradePaletteEntry(entry);
            if (d.known && itemIdForName(d.name) && (!itemIdForName(name) || d.name == name || damage > 0)) {
                block = d;
                isBlock = true;
                name = d.name;
            }
        }
    }
    if (!itemIdForName(name)) { logOnce("unknown item " + name + " in a chest; slot shown empty"); return false; }
    out.slot = int(intOf(e, "Slot"));
    out.name = name;
    out.count = uint16_t(count > 255 ? 255 : count);
    out.blockRuntimeId = isBlock ? blockDescHash(block) : 0;

    Tag tag;
    tag.type = 10;
    if (const Tag* t = e.get("tag"); t && t->type == 10) tag = *t;
    const bool durable = name.find("potion") == string::npos && !isBlock && damage > 0 &&
        (name.find("_sword") != string::npos || name.find("axe") != string::npos || name.find("_shovel") != string::npos ||
         name.find("_hoe") != string::npos || name.find("_helmet") != string::npos || name.find("_chestplate") != string::npos ||
         name.find("_leggings") != string::npos || name.find("_boots") != string::npos || name == "minecraft:bow" ||
         name == "minecraft:shears" || name == "minecraft:fishing_rod" || name == "minecraft:flint_and_steel");
    if (durable && !tag.get("Damage")) tag.fields["Damage"] = num(3, damage);
    else if (!durable && !isBlock && damage >= 0 && variantName(stringOf(e, "Name"), damage) == stringOf(e, "Name"))
        out.aux = uint32_t(damage);
    if (!tag.fields.empty()) {
        out.nbt += char(10);
        name16(out.nbt, "");
        payload(out.nbt, tag);
    }
    return true;
}

// Item frames hold one item. Current saves already have what the client expects, so those are left
// alone; legacy items (numeric ids, "minecraft:wool" + damage, ...) are rewritten to current names.
void upgradeItemFrame(Tag& e) {
    auto rot = e.fields.find("ItemRotation");
    if (rot != e.fields.end() && rot->second.type >= 1 && rot->second.type <= 4) { // old saves: 0-7 steps of 45 degrees
        const float degrees = float(rot->second.i) * 45.0f;
        int32_t bits;
        memcpy(&bits, &degrees, 4);
        rot->second = num(5, bits);
    }
    auto it = e.fields.find("Item");
    if (it == e.fields.end()) return;
    Tag& item = it->second;
    if (item.type != 10 || intOf(item, "Count") <= 0) { e.fields.erase(it); return; }
    const string name = stringOf(item, "Name");
    if (!name.empty() && name.find(':') != string::npos && itemIdForName(name) && !item.get("id")) return;
    ChestItem ci;
    if (!chestItem(item, ci)) {
        logOnce("an item frame holds an item that cannot be identified; the frame is shown empty");
        e.fields.erase(it);
        return;
    }
    Tag fresh;
    fresh.type = 10;
    fresh.fields["Name"] = str(ci.name);
    fresh.fields["Count"] = num(1, ci.count);
    fresh.fields["Damage"] = num(2, ci.aux);
    fresh.fields["WasPickedUp"] = num(1, 0);
    if (!ci.nbt.empty()) {
        size_t off = 0;
        Tag root;
        if (readNbt(reinterpret_cast<const uint8_t*>(ci.nbt.data()), ci.nbt.size(), off, root) && root.type == 10)
            fresh.fields["tag"] = std::move(root);
    }
    item = std::move(fresh);
}

} // namespace

bool savedItemFromTag(const Tag& item, ChestItem& out) { return item.type == 10 && chestItem(item, out); }

string classicNbt(const Tag& root) {
    string out(1, char(10));
    name16(out, "");
    payload(out, root);
    return out;
}

string skullBlockName(int64_t type) {
    static const char* names[] = {"skeleton_skull", "wither_skeleton_skull", "zombie_head", "player_head",
                                  "creeper_head", "dragon_head", "piglin_head"};
    return type >= 0 && type < 7 ? string("minecraft:") + names[type] : string();
}

void upgradeBlockEntityForClient(Tag& e) {
    const string id = stringOf(e, "id");
    if (id == "Sign" || id == "HangingSign") upgradeSign(e);
    else if (id == "Skull") upgradeSkull(e);
    else if (id == "Chest") e.fields.erase("Items");
    else if (id == "Furnace" || id == "BlastFurnace" || id == "Smoker") { e.fields.erase("Items"); e.fields.erase("LBItems"); }   // the screen gets them when it opens
    else if (id == "BrewingStand") { e.fields.erase("Items"); e.fields.erase("LBItems"); e.fields.erase("LBBrewing"); }
    else if (id == "ItemFrame" || id == "GlowItemFrame") upgradeItemFrame(e);
}

vector<ChestItem> chestItemsFrom(const Tag& entity) { return itemsFrom(entity, 27); }

vector<ChestItem> itemsFrom(const Tag& entity, int maxSlots) {
    vector<ChestItem> out;
    const Tag* items = entity.get("Items");
    if (!items || items->type != 9) return out;
    for (const Tag& e : items->list) {
        ChestItem c;
        if (e.type == 10 && chestItem(e, c) && c.slot >= 0 && c.slot < maxSlots) out.push_back(std::move(c));
    }
    return out;
}
