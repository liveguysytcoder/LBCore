# Doors, trapdoors, gates, levers, buttons

No redstone power: these only change their own state.

| Block | By hand | Notes |
|---|---|---|
| doors (all woods, all copper) | yes | either half moves both; iron: no |
| trapdoors (wood, copper) | yes | stay waterlogged; iron: no |
| fence gates | yes | open away from the player |
| lever | yes | on / off |
| buttons | yes | stone and polished blackstone release after 20 ticks, wood after 30 |

Sneaking with an item in hand places instead. Spectators cannot use any of them. Clicking an iron door or trapdoor
behaves like clicking any block. With lobby protection only operators can use them.

Code: `World/Openables.cpp` (rules, sounds, timers), the click in `Packets/ItemUse.cpp`,
`decodeBlockHash()` in `World/BlockUpgrade.cpp` (states from the block hash).

## Saving
Open, on and pressed are block states in `block_edits.bin`. Buttons still waiting are in `button_ticks.nbt` (per
dimension) with the ticks left; it is written at shutdown and at most every 200 ticks. After a crash a button may stay
pressed; using it releases it. Timers count game ticks, so `/tick freeze` and `/tick rate` apply.

## Placing and support
Doors (iron too) need two free cells and a solid block below. They face the way the player looks; the hinge goes right
beside another door or where the right side has more wall. Breaking either half removes both and drops one door.
Levers and buttons attach to the clicked face and drop as items when that block is removed. Gravity blocks fall through
an opened trapdoor.

## Doors with two halves
The lower half owns open and direction, the upper half the hinge. A click writes both consistently. A lone half toggles
alone.

## Collision (height only)
Shut door 1.0, open door 0: the thin panel at the side of an open door is not represented. Trapdoor: open 0, shut at
the bottom 3/16, shut at the top 1.0. Gate: shut 1.5, open 0. Unknown state: 1.0, logged once.

## Not done
- Trapdoors and fence gates are not oriented by this work.
- A door stays when the block under it is removed.
- Copper scraping/waxing, arrows on buttons, double-door linking.

## To check with a real client
Whether visitors still send the click without the Doors ability (if not, they see no chat message); doubled sounds;
one click arriving twice; copper trapdoor close sound; button, lever and door pitches; held right-click behaviour.
