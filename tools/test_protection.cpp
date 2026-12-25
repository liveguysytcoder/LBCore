// Lobby protection rules: who is restricted, what is recognised as a container / decoration, the abilities
// sent to clients, the config switch and the notice rate limit. No networking involved.
#include "../Config/Config.h"
#include "../LBBNet/Packets/GameMode.h"
#include "../LBBNet/Server/Protection.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace std;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static void writeFile(const fs::path& p, const string& text) { ofstream f(p, ios::trunc); f << text; }

static const protect::Action kAll[] = {
    protect::Action::BreakBlock, protect::Action::PlaceBlock, protect::Action::UseContainer,
    protect::Action::ChangeDecoration, protect::Action::DamageDecoration, protect::Action::UseDoor};

int main() {
    const fs::path dir = fs::temp_directory_path() / "lbcore_protection_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // ---- config: on by default ----
    CHECK(getConfig().lobbyProtection);                    // built-in default, before any file is read
    CHECK(protect::enabled());
    writeFile(dir / "none.properties", "motd=x\n");        // a server.properties written before this feature existed
    loadConfig((dir / "none.properties").string());
    CHECK(protect::enabled());
    writeFile(dir / "typo.properties", "lobby-protection=maybe\n");
    loadConfig((dir / "typo.properties").string());
    CHECK(protect::enabled());                             // a typo never switches protection off
    for (const char* off : {"false", "0", "no", "off"}) {
        writeFile(dir / "off.properties", string("lobby-protection=") + off + "\n");
        loadConfig((dir / "off.properties").string());
        CHECK(!protect::enabled());
        writeFile(dir / "on.properties", "lobby-protection=true\n");
        loadConfig((dir / "on.properties").string());
        CHECK(protect::enabled());
    }
    loadConfig((dir / "generated.properties").string());   // missing file: a default one is written
    {
        ifstream f(dir / "generated.properties");
        const string text((istreambuf_iterator<char>(f)), {});
        CHECK(text.find("lobby-protection=true") != string::npos);
    }

    // ---- who is restricted ----
    ClientState visitor, op;
    visitor.isOperator = false;
    op.isOperator = true;
    for (protect::Action a : kAll) {
        CHECK(!protect::allowed(visitor, a));
        CHECK(protect::allowed(op, a));
        CHECK(protect::actionName(a)[0] != 0 && protect::denyMessage(a)[0] != 0);
    }
    CHECK(protect::appliesTo(visitor) && !protect::appliesTo(op));
    // the unknown-action fallback never crashes and never returns null
    CHECK(protect::denyMessage(protect::Action::Count_) != nullptr);

    // ---- abilities sent to the client ----
    // kDoors too: opening a door or flipping a switch changes the world, so visitors no longer get that ability.
    const uint32_t taken = gm::kBuild | gm::kMine | gm::kDoors | gm::kAttackMobs;
    for (int32_t mode : {gm::Survival, gm::Creative, gm::Adventure, gm::Spectator}) {
        visitor.gameMode = op.gameMode = mode;
        const uint32_t vanilla = gm::enabledAbilities(mode, false);
        CHECK(protect::enabledAbilities(visitor) == (vanilla & ~taken));
        CHECK((protect::enabledAbilities(visitor) & taken) == 0);
        CHECK(protect::enabledAbilities(op) == gm::enabledAbilities(mode, true));   // operators: exactly as before
    }
    visitor.gameMode = gm::Survival;
    CHECK((protect::enabledAbilities(visitor) & gm::kContainers) != 0);   // inventory screen etc. untouched
    CHECK((protect::enabledAbilities(visitor) & gm::kAttackPlayer) != 0);

    // ---- block classification ----
    using protect::BlockUse;
    for (const char* n : {"minecraft:chest", "minecraft:trapped_chest", "minecraft:barrel", "minecraft:furnace",
                          "minecraft:blast_furnace", "minecraft:smoker", "minecraft:hopper", "minecraft:dropper",
                          "minecraft:dispenser", "minecraft:brewing_stand", "minecraft:lectern", "minecraft:undyed_shulker_box",
                          "minecraft:red_shulker_box", "minecraft:ender_chest", "minecraft:decorated_pot", "chest"})
        CHECK(protect::classifyBlockUse(n) == BlockUse::Container);
    for (const char* n : {"minecraft:item_frame", "minecraft:glow_item_frame", "minecraft:flower_pot", "minecraft:oak_sign",
                          "minecraft:standing_sign", "minecraft:wall_sign", "minecraft:cherry_hanging_sign", "item_frame"})
        CHECK(protect::classifyBlockUse(n) == BlockUse::Decoration);
    for (const char* n : {"minecraft:stone", "minecraft:air", "minecraft:oak_planks", "minecraft:crafting_table",
                          "minecraft:oak_door", "minecraft:lever", "minecraft:bedrock", "mymod:thing", "",
                          "minecraft:chain", "minecraft:glass"})
        CHECK(protect::classifyBlockUse(n) == BlockUse::None);
    CHECK(protect::actionForBlockUse(BlockUse::Container) == protect::Action::UseContainer);
    CHECK(protect::actionForBlockUse(BlockUse::Decoration) == protect::Action::ChangeDecoration);

    // ---- notice rate limit: first refusal always, then one every kNoticeIntervalMs, per action ----
    ClientState p;
    const int64_t t0 = 1000000;
    CHECK(protect::noticeDue(p, protect::Action::BreakBlock, t0));
    CHECK(!protect::noticeDue(p, protect::Action::BreakBlock, t0 + 1));
    CHECK(!protect::noticeDue(p, protect::Action::BreakBlock, t0 + protect::kNoticeIntervalMs - 1));
    CHECK(protect::noticeDue(p, protect::Action::PlaceBlock, t0 + 5));      // another action has its own timer
    CHECK(protect::noticeDue(p, protect::Action::BreakBlock, t0 + protect::kNoticeIntervalMs));
    CHECK(protect::noticeDue(p, protect::Action::DamageDecoration, 1));     // tiny clock values are fine too
    CHECK(protect::noticeDue(p, protect::Action::Count_, t0));              // out of range: never indexes past the array

    fs::remove_all(dir);
    printf(failures ? "%d FAILURES\n" : "protection tests passed\n", failures);
    return failures != 0;
}
