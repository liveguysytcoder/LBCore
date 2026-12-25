# Furnaces, blast furnaces and smokers

Source: `LBBNet/Server/Smelting.*` (what cooks, what burns), `Furnace.*` (the furnace itself),
`FurnaceUI.*` (the screen and item moves). Tests: `tools/test_furnace.cpp`.

## What works

* Right-click a furnace, blast furnace or smoker: the screen opens (ingredient, fuel, output). Lobby protection still
  applies: a visitor cannot open it; operators and players where protection allows it can. Spectators cannot.
* Vanilla rules, 20 ticks a second: a furnace cooks an item in 10 s, a blast furnace and a smoker in 5 s; one coal
  cooks 8 items; the fuel is only burnt when there is something to cook and room for the result; progress fades
  twice as fast as it grows when the fire is out; a lava bucket leaves an empty bucket.
* Recipes (`Smelting.cpp`): ores and raw metals (furnace + blast furnace), iron / gold / chainmail tools and armor to
  nuggets, raw foods and kelp (furnace + smoker), sand, cobblestone, clay, stone, logs to charcoal, glazed terracotta and
  the other usual furnace recipes. Fuels: coal, charcoal, logs, planks and the other wooden items, sticks, wool, blaze rods,
  coal blocks, dried kelp blocks, lava buckets, boats and so on (nether wood does not burn, as in vanilla).
* The block changes to its lit variant (`lit_furnace`, ...) and back, facing the same way.
* Progress is saved: contents, cook time, burn time and burn duration go to `block_data.nbt` of the dimension, written
  at once after every item move and every five seconds while cooking, and at shutdown. A furnace of the map keeps
  whatever the map saved (contents, half-cooked item, fire) the first time somebody opens it; the map file itself is
  never written.
* Breaking a furnace drops what is inside, once.

## Checks (no duplication)

* The server owns the slots; the client's numbers are never trusted. Counts are clamped to what is really there,
  stack limits apply, the output slot is take-only, the fuel slot takes fuel only, a request for a screen that is not
  open changes nothing, and a request that fails changes nothing.
* The screen closes (cursor items return to the inventory) when the block is broken or the player walks away.
* Two players looking at the same furnace see each other's changes; only one of them gets a given item.
* After a move the furnace and the player are both written to disk, one right after the other.
* `tools/test_furnace.cpp` replays 4000 random item requests and checks that no item is created or lost.

## Not done / know this

* Experience: the furnace keeps the XP it earned (`StoredXPInt`). Taking anything out of the result slot pays all of it as
  XP orbs at your feet (the fraction is a chance, as in vanilla). See `docs/EXPERIENCE.md`.
* Furnaces nobody has opened are not ticked (like an unloaded chunk): a map furnace that was burning when the map was saved
  stays that way until someone opens it. A lit furnace that you leave keeps cooking while the server runs.
* Hoppers, campfires and automation are not part of this server.
* The screen packets (open, contents, progress) follow the protocol as documented, but I could not test them with a real
  client; the first run on a phone is the real test.
* Item values come from the game's data as known; an item the server's registry does not know cannot be cooked and is logged.

## The other workstations

| workstation | state |
|---|---|
| crafting table | already working (`Crafting.*`, `docs/CRAFTING.md`) |
| furnace, blast furnace, smoker | working, this page |
| stonecutter, smithing table (netherite upgrade) | working, see `docs/CRAFTING.md` |
| anvil, enchanting table, grindstone, loom | working, see `docs/WORKSTATIONS.md` |
| brewing stand | working, see `docs/BREWING.md` |
| cartography table | working, see `docs/MAPS.md` |
