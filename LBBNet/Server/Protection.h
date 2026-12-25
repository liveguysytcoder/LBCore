#pragma once
// ---------------------------------------------------------------------------
// Lobby protection: players who are not operators cannot change the world.
//
//   * visitors (everyone who is not an operator -- members and the "visitor" level alike)
//     cannot break or place blocks, open or change containers (chests, furnaces, ...),
//     change decorations (item frames, flower pots, signs) or damage decorations
//     (armor stands, paintings);
//   * operators (/op, permissions.json, operators= in server.properties) are never restricted;
//   * on by default; `lobby-protection=false` in server.properties turns it all off.
//
// It protects the whole world the server serves, whatever map that is: nothing here knows a
// map, a coordinate or a block layout, only block NAMES (to recognise containers/decorations).
//
// Two layers, because a client can only be asked, never forced:
//   1. what the client is told (UpdateAbilities: no Build / Mine / AttackMobs for visitors, the
//      same mechanism vanilla Adventure mode uses), so an honest client does not even try;
//   2. what the server enforces: every handler that changes something asks guard() first.
//
// HOW TO PROTECT A NEW FEATURE
//   1. Pick the matching Action below (or add one: an enum value plus one row in kActions in
//      Protection.cpp -- name and the message the player sees).
//   2. First thing in the handler, before anything is changed:
//          if (!protect::guard(state, protect::Action::PlaceBlock, "minecraft:bucket")) {
//              /* put back whatever the client already showed (UpdateBlock, inventory slot, ...) */
//              return;
//          }
//   3. That is all: operators pass, visitors are refused, the refusal is logged and the player
//      is told (rate limited, so a held mouse button does not flood chat), and the config switch
//      covers the new feature too.
//   A block that must not be right-clicked by visitors (a new kind of container or decoration)
//   only needs its name added to the tables at the top of Protection.cpp.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include "../../LBNet/Server/Clients.h"

namespace protect {

enum class Action {
    BreakBlock,        // destroy a block
    PlaceBlock,        // place a block (or anything that ends up as one)
    UseContainer,      // open / put into / take out of a chest, barrel, furnace, hopper, ...
    ChangeDecoration,  // right-click an item frame, flower pot, sign, armor stand, ...
    DamageDecoration,  // hit an armor stand, painting, ...
    UseTool,           // till, strip or make a path with a tool
    HurtMob,           // hit a server mob (visitors-can-hurt-mobs can override the lobby setting)
    UseDoor,           // open a door, trapdoor or gate, flip a lever, press a button
    Count_             // keep last
};

enum class BlockUse { None, Container, Decoration };

// lobby-protection in server.properties (default true).
bool enabled();

// True if the protection applies to this player: switched on and not an operator.
bool appliesTo(const ClientState& s);

// The decision, with no side effects: may this player do this?
bool allowed(const ClientState& s, Action a);

// The decision plus the consequences of a refusal: logged and the player told (at most once every
// few seconds per player and action). Returns true if the action may go ahead. `target` is only
// used for the log line (a block name, an entity id, ...).
bool guard(ClientState& s, Action a, const std::string& target = std::string());

// Short name ("break block") and the message a refused player sees.
const char* actionName(Action a);
const char* denyMessage(Action a);

// What right-clicking a block of this name does: opens a container, changes a decoration, or nothing
// worth protecting. Accepts names with or without the "minecraft:" prefix.
BlockUse classifyBlockUse(const std::string& blockName);
// The action that guards right-clicking this kind of block (UseContainer / ChangeDecoration).
Action actionForBlockUse(BlockUse use);

// gm::enabledAbilities() for this player with the protection applied: visitors lose Build, Mine
// and AttackMobs. Use this wherever abilities are sent to a client.
uint32_t enabledAbilities(const ClientState& s);

// True if the notice for this action is due now (and records it): the first refusal always is, then
// one every kNoticeIntervalMs. Exposed for the tests.
constexpr int64_t kNoticeIntervalMs = 3000;
bool noticeDue(ClientState& s, Action a, int64_t nowMs);

}  // namespace protect
