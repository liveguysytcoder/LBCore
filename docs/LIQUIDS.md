# Water and lava

Vanilla-style liquids for any imported map. Nothing is hard-coded to a map: everything is read from the blocks that are really in the world.

## Settings (server.properties)
- `liquid-flow=true` – `false` switches the whole system off (buckets then do nothing either).
- `liquid-updates-per-tick=32` – most flow updates per game tick (1-512). Lower it if the phone lags; liquids just flow slower. Neighbour checks are limited to 8x this value per tick.

## What it does
- Sources, flowing levels, falling water, drying up when the source is removed.
- Water: 7 blocks, update every 5 ticks. Lava (Overworld rules): 3 blocks, every 30 ticks. Both flow towards the nearest drop (4 / 2 blocks).
- Infinite water (2 sources next to a cell with a floor). Lava is never infinite.
- Lava + water: source lava -> obsidian, flowing lava -> cobblestone, lava falling onto water -> stone.
- Flow washes away plants, torches, redstone dust, rails, buttons, etc. Water drops the items, lava destroys them.
- Waterlogging: stairs, slabs, trapdoors, fences, walls, panes, bars, chains, lanterns, ladders, signs. Breaking the block leaves a water source.
- Buckets: scoop a source (or the water inside a block), pour a source or waterlog a block. Survival swaps bucket/filled bucket (a stack of buckets gives one filled bucket to the inventory, or drops it if full). Creative uses nothing up. Lobby protection (break/place), game mode and reach apply.

## What is and is not updated
- Only chunks a player currently has. Work in other chunks waits and resumes when a player gets the chunk.
- Liquids that come with a map never move until a block next to them changes (nothing scans the world).
- Unknown liquid states are logged once and left alone.

## Files
- `liquid_layer1.bin` – waterlogged water (the second block layer), append-only like `block_edits.bin`.
- `liquid_ticks.nbt` – flow updates still pending; written every ~10 s and at shutdown. A hard crash can lose the pending part (the blocks themselves are saved as usual).
Both are moved away together with the other state by a world reset.

## Known differences from the real game
- Waterlogged water is a still source: it does not leak out of its block, and flowing water does not waterlog blocks.
- No face-occlusion rules (water passes through every non-solid cell), no fire, sponges, cauldrons, dispensers or ice, no random lava slow-down.
- Lava uses Overworld rules only (this server has no Nether).
- A water source in mid-air feeds several falling columns that thin out slowly after removal.
- Pouring a bucket into the opposite liquid does not trigger obsidian until a neighbour update; flowing contact does.
Real Bedrock behaviour could not be compared here; rules follow the Java/Bedrock flow algorithm.

## Tests
`test_liquids [map]` (CMake target, `ctest -R liquids`). It takes a few minutes because lava is slow in real time.
