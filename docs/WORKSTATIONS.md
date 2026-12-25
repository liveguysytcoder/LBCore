# Anvil, enchanting table, grindstone, loom, cartography table

Right-click the block and the screen opens for everybody (nothing is stored in these blocks). The server does all the work: it
looks at what is really in the screen's slots, works out the result itself, takes the items and the experience levels itself and
puts the result in the output slot. What the client says it predicted is never trusted, and the "Consume" actions that follow
a craft are ignored for slots the server already emptied (so nothing is paid twice). A refused craft changes nothing, and since
a request is all or nothing, the actions after a failed one are not applied either.

Closing the screen (or leaving, dying) gives every item back, like the other stations.

## Anvil
* Repair with the item's material (a quarter of its durability per piece, 1 level each, only as many pieces as needed), combine two
  of the same item (durabilities add up plus 12 %), apply an enchanted book, combine two books, rename.
* Vanilla costs: enchantment power x rarity (books count half), +1 per clash with an enchantment already there, +1 for a
  rename, plus the item's "prior work" penalty (`RepairCost`, doubles +1 with every use). 40 levels or more is "too expensive"
  unless you are in creative; a rename alone is capped at 39. Creative players pay nothing.
* The name comes from the request's text list. The name the screen pre-fills ("Diamond Sword") is not treated as a rename.
* Not done: the 12 % chance of the anvil block getting damaged.

## Grindstone
* Takes the enchantments off an item (curses stay), or joins two damaged items of one kind (durabilities add up plus 5 %). An
  enchanted book becomes a plain book. The prior-work penalty is reset.
* The experience (half the removed enchantment power, rounded up, plus a random part) comes out as XP orbs at the player.

## Loom
* One banner + one dye (+ a pattern item for the special designs: flower, creeper, skull, Mojang, globe, piglin, flow, guster)
  adds one layer, up to 6. The pattern item is not used up.
* Design ids: `bs ts ls rs cs ms drs dls ss cr sc ld rud lud rd vh vhr hh hhb bl br tl tr bt tt bts tts mc mr bo cbo bri gra gru`
  plus the special ones above. An unknown id is refused.

## Enchanting table
* Putting an item in makes the server offer three options (`PlayerEnchantOptions`) from the item, the number of bookshelves
  (ring two blocks away, one or two high, nothing in between, at most 15) and a per-player seed. The seed changes after every
  enchantment. Option costs, enchantment choice and the "keep adding enchantments" chance follow vanilla.
* Picking option n costs n levels and n lapis lazuli (the number on the button is the level you must have). Creative: free.
  Exactly the enchantments that were offered are applied. A plain book becomes an enchanted book.
* Treasure enchantments (mending, curses, frost walker, soul speed, swift sneak, wind burst, lunge) are not offered.

## Cartography table
Zoom out (map + paper), clone (map + empty map), lock (map + glass pane) and paper -> empty map. Rules, map storage and the
unverified protocol facts: `docs/MAPS.md`.

## Item data
`ItemRules.cpp` reads and writes the item's NBT: `Damage`, `RepairCost`, `display.Name`, `ench` (list of `{id, lvl}`) and a
banner's `Patterns`. Other tags are kept untouched. The enchantment ids and highest levels are checked in the tests against
the enchanted books of the game's own creative menu; the cost / rarity / compatibility numbers and the durability and
repair-material tables are vanilla's, written from memory.

## Not verified against a real client (please test on your phone)
These I could not check offline. The server logs a `[Workstation]` line whenever it refuses something; with `LB_LOG_ITEMSTACK=1`
every request is printed, so a wrong layout shows up as a packet dump you can send back.
* The byte layouts of the grindstone action (recipe id + cost) and the loom action (pattern + count), and the container
  names the client uses for these screens' slots (anvil 0/1, enchanting 22/23, loom 41/42/43, grindstone 50/51).
* `PlayerEnchantOptions`: the field order, the "slot flags" value (sent as 0) and which of the three enchantment lists each
  enchantment is put in. The recipe ids of the options start at 900000.
* The banner layer colour numbering (0 black ... 15 white, like the banner's own data).
* The anvil's result and cost are worked out by the server; if a client shows a different preview, the server's result wins.

## Not done
* The brewing stand is done: see `docs/BREWING.md`.
* Enchanting/anvil for the spear and other very new items are only as good as the item names the tables know.

Tests: `tools/test_workstations.cpp` (rules as pure functions, then whole requests built byte by byte for each screen).
