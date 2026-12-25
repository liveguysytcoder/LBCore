# Crafting

The 2x2 inventory grid and the crafting table work in survival, adventure and creative. Turn the whole thing off with
`crafting=false` in `server.properties` (no recipes are sent and no craft is accepted).

## How a craft is checked

* The client only says "I crafted recipe N, k times". The server looks at what is **really** in that player's grid,
  finds out whether recipe N matches it (shape, mirror image, offset inside the grid, tags such as "any planks"),
  checks that every needed item is there `k` times, and only then takes the items and puts the result in the output slot.
  A recipe that does not match, a made-up recipe number, a second craft before the last result was taken, or a result
  larger than one stack is refused and **changes nothing**.
* The "Consume" actions a client sends after a craft are not applied a second time.
* Recipe book / shift-click (CraftRecipeAuto): the server takes the ingredients itself, from the grid first, then the
  inventory, all or nothing.
* Milk buckets and honey bottles leave an empty bucket / glass bottle behind.
* Items in the grid, a result nobody took, and the cursor are given back when the screen closes, when the player dies,
  and when they leave (before saving). What does not fit in the inventory is dropped at the player's feet.
* A crafting table that is broken or too far away closes (items returned).
* Right-clicking a crafting table opens it for everyone, also lobby visitors: it stores nothing, so lobby protection
  has nothing to protect. Sneaking with an item in hand places the item instead, as in vanilla.

## Recipes

`tools/gen_recipes.py` writes `LBBNet/Server/RecipeData.cpp` (1069 recipes, 14 item tags). Every item name is checked
against `ItemLookupData.cpp` and `CreativeItemData.cpp`; a recipe with an unknown item is dropped and reported.
Edit recipes in the script and run `python3 tools/gen_recipes.py` (add `--report` to list creative-menu items that look
craftable but have no recipe).

Covered: all wood families (planks, stairs, slabs, fences, gates, doors, trapdoors, buttons, plates, signs, hanging signs,
boats, chest boats, shelves, bamboo, crimson, warped), tools, weapons, armor (leather to diamond and copper), stone / brick / sandstone /
quartz / prismarine / purpur / blackstone / deepslate / tuff / mud / resin / copper stairs, slabs and walls, storage blocks,
redstone, rails, minecarts, food, all 16 colours of wool, carpet, beds, banners, stained glass and panes, terracotta, concrete powder,
candles, shulker boxes, bundles and harnesses (dyed with any dye), every dye mix, copper waxing, firework rockets (flight 1-3),
dyed leather armor (one dye, undyed piece).

## What is NOT covered (please read)

* **Recipes I do not know.** This game version has items newer than the recipes I can write from memory: sulfur, cinnabar, poplar,
  wool and concrete stairs and slabs (64 items), copper chests and some copper doors, and the new copper armor / tools details.
  `--report` lists them. Add the recipe to the script when you know it.
* **Special "multi" recipes**: banner patterns on banners, banner and book copying, map cloning / extending / locking, shield decoration,
  tipped arrows, repairing two tools into one, firework stars and rockets with stars, re-dyeing already dyed armor or mixing several dyes.
  The client recognises these by internal ids I cannot check offline, and several need item data (maps, patterns) this server
  does not have. Armor that already carries item data (enchantments, a colour) is not accepted by the dye recipes, so nothing is destroyed.
* Smelting, stonecutter, smithing, loom, anvil, grindstone, enchanting table, cartography table: other screens, not crafting.
* Suspicious stew (one recipe per flower with a different effect) is not included.

## Not tested against a real client (important)

I could run everything on the server side (`test_crafting`: 1069 recipes find themselves, matching, taking, anti-duplication,
requests built byte by byte, giving items back). I could not run a real client, so three wire details are my best reading of
the protocol and are the first thing to check:

1. **CraftingData layout** (`CraftingDataPacket.cpp`, `writeIngredient`): item descriptor + stack size as `u16`. If a client
   leaves right after joining, or the log shows `PacketViolationWarning ... packetId=52`, the server stops sending recipes for
   the rest of its run (players can still join) and prints a message. Set `crafting=false` to skip recipes at once.
2. **Crafting grid slot numbers**: 2x2 = slots 28..31, 3x3 = slots 32..40 in container 13 (CraftingInput), result = slot 50
   of container 60. A client using other numbers shows `[Crafting] client used crafting slot N which is not a grid slot` once.
3. **CraftRecipeAuto layout**: one count byte, with a fallback for two. The log says `auto-craft request used the two-count layout`.

If something misbehaves, run with `LB_LOG_ITEMSTACK=1` and send the log lines starting with `[Crafting]` and the item stack request dumps.

## Stonecutter and smithing table

Right-click opens them for everybody (they hold no items, so lobby protection does not apply). Same rules as the crafting grid:
the server checks what is really in the slots, takes the items itself and makes the result itself; items left in the screen go back
to the inventory when it closes, on death and on disconnect; the screen closes when the block is broken or the player walks away.

* **Stonecutter** (`gen_recipes.py`, `sc(...)`): one block in, one result out (stairs 1, slabs 2, walls 1, bricks, polished, chiseled,
  cut copper 4 / 4 / 8 ...). A recipe that does not match the input, or more crafts than items, changes nothing.
* **Smithing table**: the netherite upgrade (upgrade template + diamond piece + netherite ingot, 9 pieces). The new piece keeps the old
  piece's data (enchantments, durability, name). Armor trims are not included.
* CraftingData sends the smithing recipes in their own array. If a client rejects the packet the server first stops sending
  only the brewing potion mixes, after a second rejection also the smithing array (crafting and stonecutter keep working), and only
  after a third all recipes. The brewing stand is done: see `docs/BREWING.md`.

Not tested with a real client: the container numbers of these screens (the server goes by slot number: stonecutter input 3,
smithing 51 base / 52 addition / 53 template) and the smithing array layout.

### Other workstations

Anvil, enchanting table, grindstone, loom and cartography table are done: see `docs/WORKSTATIONS.md` and `docs/MAPS.md`.
