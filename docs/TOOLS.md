# Tools and melee weapons

Source: `LBBNet/Server/ToolRules.*` (data: hardness, tools, tiers, speed, durability, damage),
`ToolUse.*` (wear, tilling, stripping, paths), `LBBNet/Packets/BlockDrops.cpp`. Tests: `tools/test_tools.cpp`.

## Mining
* Vanilla break time from hardness, tool kind, tier and Efficiency. The client times the mining itself; the server
  uses these numbers for the crack animation and does **not** reject a break that finishes too early.
* Pickaxe tiers, shovel for snow, shears / sword for cobweb. A wrong tool means no drops (and no ore XP).
* Shears collect leaves, vines, grass, ferns and the like. Gravel can drop flint.
* Fortune: ores, redstone, glowstone, sea lantern, melon, amethyst cluster, gravel.
* A block with no rule: hardness 1.5, any tool, drops itself, logged once.

## Durability
Breaking: tools 1, sword 2, shears also on plants. Hitting: sword 1, digging tools 2. Unbreaking and the
`Unbreakable` tag are honoured. Creative players wear nothing.

## Using tools on blocks (right-click)
| tool | block | result |
|---|---|---|
| hoe | grass block, dirt, path | farmland (needs air above) |
| hoe | coarse dirt / rooted dirt | dirt (rooted dirt drops hanging roots) |
| shovel | grass block, dirt, coarse, rooted, mycelium, podzol | path (needs air above) |
| axe | log, wood, stem, hyphae, bamboo block | stripped, same direction |

Lobby protection (`use tool`) applies. Changes are saved like any other block edit.

## Combat (Bedrock values)
* Damage including the player's 1: sword 5-9, axe 4-8, pickaxe 3-7, hoe 3-7, shovel 2-6 (wood/gold lowest,
  copper = stone), trident 9, mace 6. Falling hit: x1.5.
* No attack cooldown (that is Java). A victim is immune for half a second after a hit.
* Knockback on every fresh hit; more when sprinting or with the Knockback enchantment; netherite armor resists.
  The strength values are approximations.

## Not done
Silk Touch, Sharpness and other damage enchantments, armor wear, saplings / apples from leaves, crop stages,
farmland drying or trampling, copper scraping, shears on sheep, spear and mace special attacks.
