# Projectiles: bows, crossbows, tridents, thrown items

Source: `LBBNet/Server/ProjectileRules.*` (numbers), `RangedUse.*` (what the player does), `LBBNet/World/Projectiles.*`
(flight and hits). Tests: `tools/test_projectiles.cpp`. The server decides every shot, its speed, damage and ammo.

## How a shot works

1. A click in the air (ItemUse, action 1) with a bow, an unloaded crossbow or a trident starts a draw; the game tick is
   recorded.
2. ReleaseItem action 0 ends it. Draw = ticks in between. The same item must still be in the same slot.
3. A release with no recorded start is refused (logged once). Diagnostic: with the environment variable
   `LB_RANGED_NO_START=1` it counts as a 20-tick draw.

Bow: `f = min(draw,20)/20`, `power = (f² + 2f)/3`, below 0.1 nothing happens; speed = power × 3.0; full power is a
critical shot. Needs an arrow (slots 0-35 in order; hotbar first). Infinity keeps a plain arrow, creative keeps any.
Crossbow: charge 25 / 20 / 15 / 10 ticks (Quick Charge 0-3), release loads it (arrow taken then; Infinity does not apply),
the next click fires at 3.15. Multishot: three arrows at 0, +10, -10 degrees. Piercing N: up to N + 1 players.
Scatter: gaussian, 0.0075 per direction component. Durability: one point per shot fired (bow, crossbow) or throw (trident).

## Constants

| | gravity/tick | drag air | drag water | half size |
|---|---|---|---|---|
| arrow | 0.05 | 0.99 | 0.60 | 0.25 |
| trident | 0.05 | 0.99 | 0.99 | 0.25 |
| snowball, egg, ender pearl | 0.03 | 0.99 | 0.80 | 0.125 |
| experience bottle | 0.07 | 0.99 | 0.80 | 0.125 |

One tick: move, then drag, then gravity.

## Damage and knockback

* Arrow: `ceil(speed × base)`, base 2.0 (+ 0.5 × Power + 0.5); a critical shot adds 0 .. d/2+1.
* Trident: 8, whatever the speed.
* Armor, invulnerability frames, creative immunity and death messages are those of `survival::hurt`.
* Knockback only when damage was taken: 0.4 + 0.6 × Punch sideways, 0.4 up. Flame: 100 ticks of fire.
* Snowball and egg: no damage, knockback 0.4 and the hurt flash.

## Sticking and pickup

An arrow or trident stays in the block it hits; every 5 ticks the server checks the block is still there, else it falls.
Arrows vanish after 1200 ticks stuck (or 1200 ticks of flight). Tridents never despawn. From 7 ticks after landing a
player within 1 block sideways, and from 0.5 below the feet to 1.8 above, picks it up. Creative shots can only be removed
by creative players (who get nothing); Infinity arrows and the side arrows of Multishot cannot be picked up.

## Trident

Thrown after at least 10 ticks at speed 2.5; the stack leaves the hand (kept in creative) with 1 more damage, and breaks
instead if that was its last point. After hitting a player it bounces and drops, and hits nobody again. Loyalty flies back
(after a hit, after 5 ticks stuck, or from below the world) into the first free slot, or is dropped at the owner's feet
when the inventory is full; if the owner is gone it drops where it is. Melee with a trident is unchanged.

## Thrown items

| item | speed | cooldown | on landing or hitting a player |
|---|---|---|---|
| snowball, egg | 1.5 | 4 ticks | disappears |
| ender pearl | 1.5 | 20 ticks | teleports the thrower, 5 fall damage (none in creative) |
| experience bottle | 0.7, thrown 20° higher | 4 ticks | 3-11 XP as orbs |

They are thrown by a click in the air or on a block (containers still open instead).

## Server rules

* `damage=false`: no projectile damage, knockback or fire. Because `survival::pvpEnabled()` needs damage, projectiles
  then also pass through other players. A trident is never removed by a player.
* `pvp=false`: projectiles pass through every player but the shooter; blocks still stop them.
* Creative players take no damage (the arrow is used up). Spectators and dead players are not there.
* The shooter cannot be hit in the first 5 ticks.
* Projectiles never change a block, so lobby protection needs nothing new.

## Saving

`entities.nbt`, list `Projectiles`. The owner is not saved: after a restart Loyalty is 0 and nobody is credited. A stuck
projectile keeps its direction in `vx/vy/vz`. Unreadable entries are skipped with a log line; at most 2000 are loaded.

## Out of scope

(Riptide, channeling, impaling, tipped arrows, splash and lingering potions: see EFFECTS.md.) wind charge, fire charge, fishing rod, fireworks as ammo, shields, item frames / armor stands / mobs, egg
hatching, arrows lighting blocks, arrows from the off hand.

## Not verified against a real client

1. The entity type strings (`minecraft:arrow`, `thrown_trident`, `snowball`, `egg`, `ender_pearl`, `xp_bottle`).
2. That the client sends a "use" before a draw and a `ReleaseItem` action 0 at release (`LB_RANGED_NO_START`). If it
   repeats the "use" while the button is held, each one restarts the draw and shots will be weak or refused.
3. The `chargedItem` tag making the client draw a crossbow as loaded.
4. The sound names.
5. The MovePlayer teleport for ender pearls. Positions the client sends before applying it are accepted as usual.
6. The arrow rotation bytes.

## Decisions made while building

* **Pearl and grace period:** `survival::onTeleport` grants 3 s without damage, which would cancel the pearl's own 5.
  The grace the player had before is restored afterwards.
* **Block sweep:** after the first 0.2 sub-step inside a block the face is found by bisection; without this a stuck
  arrow can end up short of the block and fall out.
* **Pickup height:** half a block below the feet counts, because an arrow in the floor is just under its surface.
  Tridents use the same 7-tick wait as arrows.
* **Pearl and bottle** use the last free point (not 0.05 inside the block), and also act when they hit a player.
* **Trident with damage off** bounces like any other hit instead of being removed (the item would be lost). A creative
  thrower's returning or dropped trident gives nothing (it never left the inventory).
* **Trident wear** is exactly 1 (Unbreaking not applied, as specified); an `Unbreakable` trident takes none.
  Creative throws do not wear.
* **No knockback** for players who cannot take damage.
* A falling arrow starts a new 1200-tick flight and is no longer critical.
* Ender pearl cooldown is separate from the other throwables' cooldown.
* The pearl sends `MovePlayer` to the others itself (`Multiplayer.cpp` is not linked into the tests).
* `forgetAll()` was added to the module for tests. `Tick.cpp`, `SetTimePacket.cpp` and `GameRulesChangedPacket.cpp`
  were added to the test source list, because the new code reads `ticking::gameTick()`.
* A draw is cancelled on death, leaving, and a hotbar change reported by MobEquipment.
