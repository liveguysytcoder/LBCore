# Lobby protection

Players who are not operators cannot change the world. Operators are never restricted.

| Visitors cannot | How it is enforced |
|---|---|
| break blocks | `PlayerActionPacket.cpp` (start, stop/predict and creative destroy) |
| place blocks | `ItemUse.cpp` |
| open or change containers (chests, barrels, furnaces, hoppers, shulker boxes, ...) | `ItemUse.cpp` (right-click on the block) |
| change decorations (item frames, flower pots, signs, armor stands, paintings) | `ItemUse.cpp` (blocks), `InventoryTransactionPacket.cpp` (entities) |
| damage decorations (armor stands, paintings) | `InventoryTransactionPacket.cpp` (UseItemOnEntity) |
| till, strip or make paths with tools | `ToolUse.cpp` |
| open or close doors, trapdoors and fence gates, flip levers, press buttons | `ItemUse.cpp` (see [DOORS.md](DOORS.md)) |

* **On by default.** `lobby-protection=false` in `server.properties` turns it off. A missing key, or a value
  that is not `false`/`0`/`no`/`off`, means on.
* **Who is an operator:** `operators=` in `server.properties`, `/op`, `permissions.json`. Everyone else
  (members and visitors) is restricted. `/op` and `/deop` take effect immediately.
* **Whole world.** It does not depend on the map, its coordinates or its blocks; containers and decorations
  are recognised by block name.
* Two layers: visitors are told (UpdateAbilities) they have no Build / Mine / Doors / AttackMobs, like Adventure
  mode, and the server refuses the action anyway. A refusal puts back what the client already showed and
  tells the player once every 3 seconds per action.

## Protecting a new feature

Everything lives in `LBBNet/Server/Protection.h`.

1. Choose the matching `protect::Action`, or add one: an enum value plus one row (name, message) in
   `kActions` in `Protection.cpp`.
2. First thing in the handler, before anything changes:

   ```cpp
   if (!protect::guard(state, protect::Action::PlaceBlock, "minecraft:bucket")) {
       // undo what the client already showed (UpdateBlock, inventory slot, ...)
       return;
   }
   ```
3. A new right-clickable block (another container or decoration): add its name to the lists at the top of
   `Protection.cpp`.

`protect::allowed(state, action)` is the same decision with no log or message, for checks that run every tick.

Tests: `test_protection` (rules, config switch, abilities, block names).
