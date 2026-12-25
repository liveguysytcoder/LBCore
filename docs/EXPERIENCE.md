# Experience

Every player has a **level** and **points** towards the next level (the green bar). Both are saved with the player
(`players/<xuid>.dat`, appended after the health fields, so older files load with 0 XP) and sent to the client as the
`player.level` / `player.experience` attributes at spawn, after respawn, after a dimension change and whenever they change.
The level steps are vanilla's: 2L+7 points up to level 15, 5L-38 up to 30, 9L-158 above.

## Where XP comes from

All XP arrives as **orbs**: small server-side entities that fall, drift towards the nearest player within 8 blocks and are
added to their XP when touched. Creative players collect them; spectators and dead players do not. Orbs of one place merge,
disappear after 5 minutes, and are saved with the other entities (`entities.nbt`, list `Orbs`), so they survive a restart.

* **Breaking ores and spawners** (survival / adventure, only when the break really gave drops; spawners always): coal 0-2,
  nether gold 0-1, lapis and nether quartz 2-5, redstone 1-5, diamond and emerald 3-7 (deepslate and lit variants too),
  spawner 15-43, sculk 1 / 5. An ore this table does not know gives nothing and is logged once.
* **Smelting**: the furnace stores the XP of what it cooked. Taking anything from the result slot pays all of it as orbs at your
  feet; the fraction of a point is a chance (0.35 XP = 35 % for one point), as in vanilla.
* `/xp <amount>` adds points, `/xp <n>L` adds levels (`/xp -3L` takes levels away), optional player; operators only.

## Dying

With `keep-inventory=false` the player drops `min(level x 7, 100)` points as orbs where they died and starts again at level 0.
With keep-inventory the XP is kept.

## Spending levels

`experience::spendLevels(player, n)` takes whole levels and refuses (changing nothing) if there are fewer. The anvil and the
enchanting table spend levels through it; the grindstone pays XP out as orbs (`docs/WORKSTATIONS.md`).

## Not done / not verified

* No mending, no XP from mobs, fishing, breeding, trading or the XP bottle (the server has no mobs).
* Orb pickup has no sound, and the orb's size on screen relies on the entity data key VALUE (15); if a client numbers it
  differently the orbs look like the smallest size but the XP is still right.
* The orb entity (`minecraft:xp_orb`) and its AddActor layout are modelled on the falling block, which a real client accepts, but a real
  client has not seen them yet.
