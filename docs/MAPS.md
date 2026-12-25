# Maps and the cartography table

## What works (tested in `tools/test_cartography.cpp`, not against a real client)
* Using an empty map in the air makes a filled map (scale 0) of the surroundings. One empty map is used up (not in creative;
  not in spectator or when dead). Without room for the filled map nothing is used.
* The cartography table: zoom out, clone, lock, and paper -> empty map.
* Map data is stored per map, survives restarts, and is rendered a few rows per tick.
* A held, unlocked map is redrawn every 100 ticks and sent again only when the picture changed.
* `MapInfoRequest` is answered with the map's picture.

## Cartography table
UI slot 12 = map, slot 13 = additional item. The server decides from the real slot contents; the recipe id is ignored.

| slot 12 | slot 13 | result | used up |
|---|---|---|---|
| filled map (not locked, scale < 4) | paper | new map id, scale + 1, same centre, rendered fresh | 1 + 1 |
| filled map | empty map | 2 maps with the same id and NBT | 1 + 1 |
| filled map (not locked) | glass pane | same id, locked | 1 + 1 |
| paper | nothing | empty map | 1 |

Everything else is refused and logged; locator maps (paper + compass) are not supported. A request is all or nothing: if a
later action in it fails, nothing is consumed and no map is created or locked (a reserved id is simply skipped).

## Formulas
* Centre of a new map: `i = 128 * 2^scale`, `cx = floor((x + 64) / i) * i + i/2 - 64` (same for z).
* Pixel (px, pz) shows the block column `centre - 64 * 2^scale + p * 2^scale`: its highest visible block (in the Nether, the
  highest one under the roof). Air, glass, barriers and light blocks are looked through.
* Colour byte = vanilla base colour * 4 + shade (2 higher than the northern neighbour, 1 level, 0 lower); 0 = transparent.
  The colour table is small (by keywords in the block name); unknown blocks are stone grey.
* Columns the map has no chunk for are transparent.

## Files (in the world's state folder)
* `maps/next_id.txt`: the next id, written before an id is given out. Ids are never reused, also across `/resetworld`.
* `maps/map_<id>.nbt`: `id, scale, x, z, dimension, locked, rendered, colors` (16384 bytes). A damaged file is logged and
  skipped. `/resetworld` moves `maps/` into `backup_before_reset/` and keeps the id counter.

## Item data
`filled_map` NBT: `map_uuid` (long), `map_name_index` (int, same number), and `map_is_locked` (int 1) after locking.

## Not verified against a real client
* The tag names `map_uuid` / `map_name_index` (from Geyser) and `map_is_locked` (a guess).
* `ClientBoundMapItemData` (67) field order; `MapInfoRequest` (68) first field; no decorations (no player arrow) are sent.
* The four multi recipes in `CraftingData`: UUIDs (from PocketMine), their byte order (`writeRealUuid` in
  `CraftingDataPacket.cpp`), network ids 800001..800004. If the client rejects the packet, the server stops sending them
  together with the potion mixes.
* Which action the client sends at the table (`CraftRecipe` 12, `CraftRecipeOptional` 15; 13 is handled too), and the
  container names 55 / 56 of the two slots.

## Log lines
`[Cartography] request: action=..., recipe=...`, `[Cartography] refused: ...`, `[Maps] ... made map N`, `[Maps] sent map N`,
`[Maps] MapInfoRequest for map N`. With `LB_LOG_ITEMSTACK=1` every item request is dumped.

## Limits
* Zoomed-out maps of large areas take a while to draw (at most 16 rows a tick), and a single row of a scale 4 map of an
  imported world may make one tick slow on a phone (not measured).
* The picture is sent whole (16384 pixels, roughly 80 KB before compression).
