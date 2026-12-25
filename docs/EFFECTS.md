# Status effects, potions and enchantments

Source: `LBBNet/Server/Effects.*`. Tests: `tools/test_effects.cpp`.

## How effects arrive
Drinking a potion, splash potion (full duration, weaker with distance), lingering potion (cloud, a quarter of the
duration), tipped arrow (data = potion + 1, an eighth), golden apples and bad food, milk and honey (remove), and
`/effect <player> <effect|clear> [seconds] [amplifier] [hideParticles]` (operators).

## What the server does with them
Speed / slowness (movement attribute), strength / weakness, instant health / damage, regeneration, poison, wither,
hunger, saturation, resistance, fire resistance, water breathing, conduit power, invisibility, health boost,
absorption, jump boost / slow falling / levitation (no fall damage as appropriate), haste / mining fatigue.
Night vision, blindness, darkness, nausea and the movement of levitation / jump boost are the client's own work.
Bad omen, village hero, trial omen, raid omen, wind charged, weaving, oozing, infested and breath of the nautilus
show as effects but do nothing more.

Harmful effects from another player need `pvp=true` and a target that can take damage. Harming mobs needs the
right to hurt mobs (lobby protection).

## Enchanted books
Every enchantment and level is in the creative menu (`LB_CREATIVE_NBT=0` hides them). Combine at an anvil.

Working: protection (all kinds), feather falling, thorns, respiration, sharpness, smite, bane, knockback, fire
aspect, looting, efficiency, silk touch, unbreaking, fortune, power, punch, flame, infinity, mending, curse of
binding, curse of vanishing, impaling, riptide, loyalty, channeling, multishot, piercing, quick charge, density,
breach. Left to the client: depth strider, aqua affinity, soul speed, swift sneak.
**No effect:** frost walker, wind burst, lunge, luck of the sea and lure (there is no fishing).

## Limits
Mobs are not slowed or sped up and their effects are not saved. Arrows do not hit mobs. Other players see no effect
particles on you. Lingering clouds are drawn with splash particles and are not saved.

## Not verified against a real client
The MobEffect (28) and LevelEvent 2002 layouts, the potion colour on thrown bottles, enchanted books in the
creative menu, drinking through ReleaseItem "consume", and the riptide push.
