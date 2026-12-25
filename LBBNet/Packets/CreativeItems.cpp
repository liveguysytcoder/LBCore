#include "CreativeItemData.h"
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>

using namespace std;

bool creativeNbtEnabled() {
    const char* e = getenv("LB_CREATIVE_NBT");
    return e && atoi(e) != 0;
}

namespace {
struct Menu {
    vector<CreativeMenuEntry> entries;
    vector<uint32_t> groups;
    unordered_map<string, const CreativeItemDef*> byName;
    unordered_map<int32_t, const CreativeItemDef*> byHash;
};

const Menu& menu() {
    static const Menu m = [] {
        Menu built;
        const bool nbt = creativeNbtEnabled();
        const char* setting = getenv("LB_CREATIVE_NBT");
        const bool books = !setting || string(setting) != "0";
        size_t limit = kCreativeItemCount;
        if (const char* e = getenv("LB_CREATIVE_LIMIT")) { size_t n = (size_t)atoi(e); if (n < limit) limit = n; }

        for (uint32_t g = 0; g < kCreativeGroupCount; g++) {
            const CreativeGroupDef& grp = kCreativeGroups[g];
            const size_t before = built.entries.size();
            const uint32_t sentGroup = (uint32_t)built.groups.size();
            for (uint32_t i = 0; i < grp.itemCount && built.entries.size() < limit; i++) {
                const CreativeItemDef& it = kCreativeItems[grp.firstItem + i];
                if (it.nbtLen > 0 && !nbt && !(books && string(it.name) == "minecraft:enchanted_book")) continue;
                built.entries.push_back({&it, g, sentGroup});
                built.byName.emplace(it.name, &it); // first one wins
                if (it.blockRuntimeId) built.byHash.emplace(it.blockRuntimeId, &it);
            }
            if (built.entries.size() > before) built.groups.push_back(g); // drop groups that ended up empty
        }
        return built;
    }();
    return m;
}
} // namespace

const vector<CreativeMenuEntry>& creativeMenuEntries() { return menu().entries; }
const vector<uint32_t>& creativeMenuGroups() { return menu().groups; }

const CreativeItemDef* creativeItemByNetId(uint32_t netId) {
    const auto& e = menu().entries;
    if (netId == 0 || netId > e.size()) return nullptr;
    return e[netId - 1].item;
}

const CreativeItemDef* creativeItemByName(const string& name) {
    const auto& m = menu().byName;
    auto it = m.find(name);
    return it == m.end() ? nullptr : it->second;
}

bool isStatelessBlockItem(const string& name) {
    static const unordered_set<string> s = [] {
        unordered_set<string> built;
        for (size_t i = 0; i < kStatelessBlockNameCount; i++) built.insert(kStatelessBlockNames[i]);
        return built;
    }();
    return s.count(name) != 0;
}

const CreativeItemDef* creativeItemByBlockHash(int32_t hash) {
    const auto& m = menu().byHash;
    auto it = m.find(hash);
    return it == m.end() ? nullptr : it->second;
}

int32_t creativeWireBlockId(const CreativeItemDef& it) {
    static const unordered_set<string> zeroed = [] {
        unordered_set<string> out;
        const char* e = getenv("LB_CREATIVE_BLOCKID_ZERO");
        if (!e) return out;
        string list = e, cur;
        for (size_t i = 0; i <= list.size(); i++) {
            if (i == list.size() || list[i] == ',') {
                if (cur.rfind("minecraft:", 0) == 0) cur = cur.substr(10);
                if (!cur.empty()) out.insert(cur);
                cur.clear();
            } else if (list[i] != ' ') cur += list[i];
        }
        return out;
    }();
    if (zeroed.empty()) return it.blockRuntimeId;
    string n = it.name;
    if (n.rfind("minecraft:", 0) == 0) n = n.substr(10);
    return (zeroed.count("all") || zeroed.count(n)) ? 0 : it.blockRuntimeId;
}
