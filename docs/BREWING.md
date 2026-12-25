# Brewing stand

Source: `LBBNet/Server/Potions.*` (recipes), `Brewing.*` (the stand itself), `BrewingUI.*` (the screen),
`ItemStackRequestPacket.cpp` (item moves), `CraftingDataPacket.cpp` (potion mixes). Tests: `tools/test_brewing.cpp`.

## What works

* Place a brewing stand, right-click it: screen with ingredient, three bottles, blaze powder. Lobby protection applies.
* Slots: 0 ingredient, 1-3 bottles, 4 fuel. Ingredient slot takes brewing ingredients only; bottle slots take potion,
  splash potion, lingering potion or glass bottle, one each; fuel takes blaze powder only.
* One blaze powder gives 20 charges, loaded as soon as the charges run out. One charge per brew. A brew is 400 ticks
  (20 s). Removing or changing the ingredient, or leaving nothing brewable, cancels; that charge is lost (as vanilla).
* Dragon breath leaves a glass bottle in the ingredient slot (dropped if the slot still holds more dragon breath).
* The block shows the filled bottle slots. Saved in `block_data.nbt`; a map's `BrewingStand` entity (Items, CookTime,
  FuelAmount, FuelTotal) is taken over on first open; breaking drops the contents once.
* A request that fails while a brewing screen is involved is rolled back completely (including earlier actions and
  dropped items), and logged with `[Brewing]`.

## Potion data values

0 water, 1 mundane, 2 long mundane, 3 thick, 4 awkward, 5/6 night vision, 7/8 invisibility, 9-11 leaping, 12/13 fire
resistance, 14-16 swiftness, 17/18 slowness, 19/20 water breathing, 21/22 healing, 23/24 harming, 25-27 poison, 28-30
regeneration, 31-33 strength, 34/35 weakness, 36 decay, 37-39 turtle master, 40/41 slow falling, 42 slowness IV,
43 wind charged, 44 weaving, 45 oozing, 46 infested.

The full table is `potions::mixes()`. Every value except 36 (decay, not brewable) can be reached from water.
Gunpowder makes any potion a splash potion; dragon breath makes a splash potion lingering.

## Not done

* Drinking and throwing potions have no effect on this server, and water bottles cannot be filled from water (get them
  from the creative menu).
* Brewing sound, hoppers, redstone.
* Stands nobody has opened are not ticked.

## NOT verified against a real client (please test)

Everything here comes from protocol documentation, other server projects or memory.

1. `ContainerOpen` type 4, window id 11; `InventoryContent` with 5 slots.
2. Container names 9 / 10 / 11 in item requests, and that the client numbers the bottle slots **1, 2, 3** in container 10.
   A different numbering is refused: `[Brewing] ... a slot number that is not a bottle slot (1-3)`.
3. `ContainerSetData` keys: 0 = brew ticks left (400 down to 0), 1 = fuel charges left, 2 = charges the fuel gave.
4. CraftingData array 8 (potion mixes): six zigzag varint32 per entry (input id, input data, reagent id, reagent data,
   output id, output data). Array 9 (container mixes): three (input id, reagent id, output id). Ids are item network ids.
5. That the client wants potion mixes listed for splash and lingering potions too (sent for all three), with reagent data 0.
6. That `brewing_stand_slot_a/b/c_bit` belong to bottle slots 1/2/3.
7. That the client can place a brewing stand with the block hash the server sends (its item has no block runtime id).

Game rules from memory, also worth a check: the data values 43-46 and their ingredients; which level II potions a
fermented spider eye cannot corrupt (leaping II and swiftness II are left alone); water + fermented spider eye = weakness
(mundane and thick potions are not accepted).

## If the client rejects CraftingData

On a `PacketViolationWarning` for packet 52 the server steps down one stage per report: first the potion mixes are no
longer sent, then the smithing recipes, then all recipes (until restart). The warning does not say which part was wrong,
so a fault in the smithing array also costs the mixes. Without the mixes the client may refuse to put ingredients into
the stand. The same is true with `crafting=false`, which sends no CraftingData content at all.
