#include "Protection.h"
#include "../Packets/GameMode.h"
#include "../../Config/Config.h"
#include <algorithm>
#include <chrono>
#include <iostream>

using namespace std;

namespace protect {

namespace {

// ---- add new actions here (same order as the enum) ----------------------------------------------
struct ActionInfo { const char* name; const char* message; };
constexpr ActionInfo kActions[] = {
    {"break block",       "You can't break blocks here."},
    {"place block",       "You can't place blocks here."},
    {"use container",     "You can't use containers here."},
    {"change decoration", "You can't change decorations here."},
    {"damage decoration", "You can't damage decorations here."},
    {"use tool",          "You can't use tools on blocks here."},
    {"hurt mob",          "You can't hurt mobs here."},
    {"use door or switch", "You can't use doors or switches here."},
};
static_assert(sizeof(kActions) / sizeof(kActions[0]) == size_t(Action::Count_), "one row per Action");
static_assert(size_t(Action::Count_) <= sizeof(ClientState::protectionNoticeMs) / sizeof(int64_t),
              "ClientState::protectionNoticeMs needs a slot per Action");

// ---- add new right-clickable blocks here --------------------------------------------------------
// Blocks that hold items. Matched by exact name (without "minecraft:").
constexpr const char* kContainerBlocks[] = {
    "chest", "trapped_chest", "ender_chest", "barrel", "furnace", "lit_furnace", "blast_furnace",
    "lit_blast_furnace", "smoker", "lit_smoker", "hopper", "dropper", "dispenser", "brewing_stand",
    "lectern", "chiseled_bookshelf", "decorated_pot", "jukebox", "crafter", "campfire", "soul_campfire",
};
// ... and by part of the name (all shulker boxes, whatever their colour).
constexpr const char* kContainerNameParts[] = {"shulker_box"};
// Blocks that are decorations you can change by clicking them.
constexpr const char* kDecorationBlocks[] = {"item_frame", "glow_item_frame", "flower_pot"};
constexpr const char* kDecorationNameParts[] = {"sign"};   // standing, wall and hanging signs of every wood

bool oneOf(const string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++) if (s == list[i]) return true;
    return false;
}
bool containsAny(const string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++) if (s.find(list[i]) != string::npos) return true;
    return false;
}
#define ONE_OF(s, a) oneOf((s), (a), sizeof(a) / sizeof((a)[0]))
#define CONTAINS_ANY(s, a) containsAny((s), (a), sizeof(a) / sizeof((a)[0]))

const ActionInfo& info(Action a) {
    const size_t i = size_t(a);
    return kActions[i < size_t(Action::Count_) ? i : 0];
}

}  // namespace

bool enabled() { return getConfig().lobbyProtection; }

bool appliesTo(const ClientState& s) { return enabled() && !s.isOperator; }

bool allowed(const ClientState& s, Action a) {
    const int mobRule = getConfig().visitorsCanHurtMobs;
    if (a == Action::HurtMob && mobRule >= 0) return s.isOperator || mobRule == 1;
    return !appliesTo(s);
}

const char* actionName(Action a) { return info(a).name; }
const char* denyMessage(Action a) { return info(a).message; }

BlockUse classifyBlockUse(const string& blockName) {
    const string n = blockName.compare(0, 10, "minecraft:") == 0 ? blockName.substr(10) : blockName;
    if (n.empty()) return BlockUse::None;
    if (ONE_OF(n, kContainerBlocks) || CONTAINS_ANY(n, kContainerNameParts)) return BlockUse::Container;
    if (ONE_OF(n, kDecorationBlocks) || CONTAINS_ANY(n, kDecorationNameParts)) return BlockUse::Decoration;
    return BlockUse::None;
}

Action actionForBlockUse(BlockUse use) {
    return use == BlockUse::Container ? Action::UseContainer : Action::ChangeDecoration;
}

uint32_t enabledAbilities(const ClientState& s) {
    uint32_t a = gm::enabledAbilities(s.gameMode, s.isOperator);
    if (appliesTo(s)) {
        a &= ~(gm::kBuild | gm::kMine | gm::kDoors);
        if (getConfig().visitorsCanHurtMobs != 1) a &= ~gm::kAttackMobs;   // the client sends no hits without it
    }
    return a;
}

bool noticeDue(ClientState& s, Action a, int64_t nowMs) {
    const size_t i = size_t(a);
    if (i >= size_t(Action::Count_)) return true;
    int64_t& last = s.protectionNoticeMs[i];
    if (last != 0 && nowMs - last < kNoticeIntervalMs) return false;
    last = nowMs;
    return true;
}

}  // namespace protect
