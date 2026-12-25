# Weather

Rain and thunder, **in the Overworld only** (`LBBNet/Server/Weather.cpp`). There is one weather state for the whole world.

## Commands (operators and the console)

| command | what it does |
|---|---|
| `/weather clear\|rain\|thunder [ticks]` | sets the weather. 0 - 1000000 ticks (20 = 1 s); left out or 0 = random 300 - 900 s |
| `/weather query` | shows the current weather |
| `/gamerule doweathercycle [true\|false]` | does the weather change by itself |
| `/gamerule dodaylightcycle [true\|false]` | does the day pass (`docs/TICKS.md`) |

With the weather cycle off, the weather stays as it is (also after a `/weather` duration has "run out").
`/gamerule` knows only these two rules.

## The natural cycle
Vanilla's two independent timers: rain lasts 12000 - 24000 ticks with 12000 - 180000 dry ticks between; thunder lasts
3600 - 15600 with 12000 - 180000 between. Thunder shows only while it also rains. `/tick freeze` stops the timers.

## Settings and saving
`weather-cycle` in `server.properties`: `auto` (default) follows the saved rule, or the map's `doweathercycle` for a new
world (on when it has none); `true` / `false` force it at every start.

The state is kept in `<world>/weather_state.txt` (written on every change, every 30 s and at shutdown). A world without
that file starts from the map's `level.dat` (`rainLevel`, `rainTime`, `lightningLevel`, `lightningTime`,
`doweathercycle`). `/resetworld` keeps it, like the time of day.

## What players see
Each client is sent `LevelEvent` 3001 / 3003 (start / stop rain) and 3002 / 3004 (start / stop thunder): when it has
joined, when the weather changes, and after a dimension change once it has finished loading. Players in the Nether or
the End are told that it is clear. StartGame carries the levels too. Rain versus snow, and no rain in deserts, is the
client's own work from the biome.

## Lightning
During a thunderstorm, about once every 20 seconds, near a random Overworld player (within 64 blocks, on the highest
block, not in biomes without rain): a `minecraft:lightning_bolt` entity for half a second and two sounds.
**It is only for show:** no damage, no fire, no charged creepers.

## Not done
Rain does not put out burning players or mobs, fill cauldrons, grow crops or lay snow. No sleeping, so nothing skips a storm.

## Not verified with a real client
The strength value sent with the start events (65535), the lightning entity and whether the client also plays its own
thunder sound for it (it would then be heard twice), and the two sound names.
Tests: `tools/test_weather.cpp`.
