# Survival: health, damage, hunger, death

Source: `LBBNet/Server/Survival.h` / `.cpp`. Tests: `tools/test_survival.cpp`.

## server.properties

| key | default | meaning |
|---|---|---|
| `damage` | `true` | `false`: nobody takes damage or loses hunger (lobbies). `/kill` still works. |
| `pvp` | `true` | `false`: players cannot hurt each other. Needs `damage=true` to matter. |
| `keep-inventory` | `false` | `true`: a player who dies keeps their items. |

Only an explicit `false`, `0`, `no` or `off` switches `damage` and `pvp` off; a typo leaves the vanilla rules.
`lobby-protection` (blocks) is separate from these: for a safe lobby use `lobby-protection=true`, `damage=false`.

## Rules

* Survival and adventure players take damage; creative and spectator players only die to `/kill`.
* Sources: fall (3 blocks free, then 1 per block, softened by water, hay, honey, beds, slime),
  drowning (15 s of air, then 2 per second), lava (4 per half second, sets you on fire), fire blocks,
  burning (1 per second, water puts it out), the void (4 per hit), suffocation inside a full block,
  starvation (stops at half a heart, Normal difficulty), other players, `/kill`.
* Arrows and thrown tridents are their own causes (`Arrow`, `Trident`; armor reduces them), see `PROJECTILES.md`.
* Armor reduces attacks only (vanilla formula, with toughness). Fall, drowning, lava, fire, void,
  suffocation and starvation ignore armor. The table of armor values is `kMaterials` in Survival.cpp,
  which source reduces what is `kCauses`.
* Half a second of invulnerability after a hit (a stronger hit counts by the difference), 3 seconds of
  grace after joining, respawning or changing dimension. The void and `/kill` ignore both.
* Hunger: sprinting, jumping, breaking blocks, attacking and healing cost exhaustion; 4 exhaustion cost
  1 saturation, then 1 food. Healing: fast at full food with saturation, slow from 18 food. Eating works
  for the foods in `kFoods`.
* Death: death animation and screen, a death message for everyone, items drop where the player died
  (unless `keep-inventory`). "Respawn" brings the player back at the world spawn in the Overworld at full
  health. A player who leaves on the death screen comes back alive at the spawn.
* Void: with damage on, falling out of the world hurts and kills; otherwise (creative, spectator, damage off)
  the player is moved back to the spawn.

## Not done

Armor wear, most enchantments, potion and status effects, difficulty setting (tools and weapons: TOOLS.md),
beds / respawn anchors, experience loss, other damage sources (cactus, magma, lightning, mobs).
