# Server mobs

Mobs have a type, a position, a dimension, health and optionally a custom name. They are saved with the world.

## Hostile mobs
`zombie`, `skeleton`, `spider`, `creeper`. They are placed with `/mob spawn` or come from the map; they do not spawn
naturally. They hunt survival and adventure players within 16 blocks that they can see (or whoever hit them, within 32),
and ignore creative and spectator players, and everyone when `damage=false`.

| mob | health | attack (easy / normal / hard) | special |
|---|---|---|---|
| zombie | 20 | melee 2.5 / 3 / 4.5 | burns in daylight |
| skeleton | 20 | arrows, keeps its distance (they ignore `pvp=false`) | burns in daylight |
| spider | 16 | melee 2 / 2 / 3, leaps | climbs walls; calm in daylight unless hit |
| creeper | 20 | explosion, 1.5 s fuse, at most 22 / 43 / 64 | fuse dies down if you get away |

Explosions hurt players and mobs. They break blocks only with `lobby-protection=false` and the map's mobGriefing rule
on; containers, decorations, liquids, doors, beds and very hard blocks always survive.

`difficulty=auto|peaceful|easy|normal|hard` (auto: the map's own, else normal). Peaceful removes hostile mobs.

## Saving
`worlds/<name>/mobs.nbt` (Overworld) and `dimension_<n>/mobs.nbt`: type, position, rotation, health, name, natural,
burning. Written when a mob appears, dies or is removed, every 5 s after changes, and at shutdown. A world reset moves
them to the backup. Entries of unknown types are logged and kept in the file.

With `import-map-mobs=true` the map's own mobs of supported types (with health and custom name) are copied in once.
The map is never written. Their original record is kept in the save; variants such as colour, baby or equipment are
not shown yet. Loaded mobs are all kept even above `max-mobs`, which only limits new ones.

Mobs in chunks no player holds are frozen.

Movement runs in the game tick (`/tick freeze` stops it):

- random wandering and standing still, with body turning and looking around
- panic: a hurt mob runs for 5 seconds, first away from the attacker
- health: pig 10, cow 10, sheep 8, chicken 4; player attacks, lava and falls hurt (chickens take no fall damage);
  players' arrows and other projectiles do not hit mobs yet. A dead mob falls over and is removed after a second
- sounds: idle calls, steps, hurt and death
- gravity, stepping up slabs, jumping up one block; fences and walls stop them
- they do not walk into lava or over drops of more than 3 blocks
- they float and swim in water and sink slowly in lava
- only mobs in chunks a player holds move

Collision is by block height, plus upright stairs (half + full side; corner stairs count as straight) and doors and
fence gates (open = passable). Trapdoors are as in [DOORS.md](DOORS.md). Top slabs, upside-down stairs and panes count as full cubes.

## Paths
A* over standing places: walls, fences, one-block steps, slabs, stairs, drops of at most 3, no lava, no deep water,
diagonals only on flat ground. With `mob-open-doors` a mob on a path also goes through shut wooden/copper doors (not
iron doors or shut fence gates). Players are only *shown* the door opening; the world is not changed or saved.
Paths are used by `/mob goto` and `/mob follow`; idle wandering stays random.

## Drops and experience
pig: porkchop 1-3. cow: leather 0-2, beef 1-3. sheep: mutton 1-2, one white wool. chicken: feather 0-2, chicken 1.
Looting adds up to one per level; a mob dying in lava drops cooked meat. A player's kill (hit within 5 s) also gives
1-3 experience.

## Natural spawning
Overworld only, every 5 s: groups of 2-4 on grass blocks, 24-64 blocks from players, in chunks they hold, light 7+,
in farm-animal biomes (plains, forests, taiga, hills, savanna, swamp: all four; jungle: no sheep; meadow: sheep;
cherry grove: pig, sheep). A map-less world counts as plains. Light is approximated: open sky straight above (dim at
night) or a light block nearby. At most 8 natural mobs within 32 blocks. Only natural mobs despawn: at once-ish
beyond `mob-despawn-distance`, after 30 s in chunks nobody holds, randomly when idle beyond 40 blocks.

Operator commands (in game or console):

    /mob spawn [type] [player]    default pig, in front of you (from the console a player is required)
    /mob remove [id|all]          default: the newest mob
    /mob list
    /mob goto [id|all] [player]      walk to where the player is now (default: newest mob, yourself)
    /mob follow [id|all] [player]    keep walking to the player
    /mob stop [id|all]

Types: pig, cow, sheep, chicken, zombie, skeleton, spider, creeper.
`/mob remove all` removes every mob in every dimension, saved ones included.

A player is sent a mob when it is in their dimension and in a chunk their client holds. Leaving that area,
changing dimension or disconnecting clears it. The mob itself stays until removed.

server.properties:

    max-mobs=50                  all dimensions together, 0-1000 (0 = no spawning)
    mob-updates-per-tick=20      show/hide packets per 50 ms over all players, 1-512
    mob-wander=true              false = no idle walking (panic, falling and floating still apply)
    natural-spawning=true        false = no natural spawning
    natural-mob-cap=16           most natural mobs (max-mobs still applies), 0-200
    mob-despawn-distance=96      32-256
    mob-path-searches-per-tick=1 0 = no pathfinding
    mob-path-max-nodes=400       places examined per search
    mob-path-max-length=48       blocks
    mob-open-doors=true
    visitors-can-hurt-mobs=auto  auto = follow lobby-protection; false = never; true = yes
    mob-physics-per-tick=50      mobs moved per game tick, 1-1000; above it they take turns and move more slowly

By default lobby protection stops non-operators hitting or using mobs; `visitors-can-hurt-mobs` overrides the
hitting part either way. The `damage` and `pvp` settings apply to players only.
