# The tick system

The server runs one **game clock: 20 ticks per second**, like vanilla (`LBBNet/Server/Tick.cpp`). Every rule that depends on time
moves exactly **one step per tick**, in vanilla's order:

1. game time and the time of day (and a time sync to the players every 200 ticks = 10 s), then the weather (`docs/WEATHER.md`)
2. liquids flowing, then blocks falling (scheduled block updates)
3. dropped items, then XP orbs, then projectiles (entities; projectiles tick in `runOneGameTick`)
4. furnaces, blast furnaces, smokers (block entities)
5. players: hunger, healing, drowning, fire, damage

No system has a wall clock of its own any more. A slow phone makes the game run slower (fewer than 20 TPS); it never skips or
doubles a step. Item life (5 minutes = 6000 ticks) and the pickup delay count ticks too.

## Keeping up

* The loop asks which ticks are due. After a stall it catches up, but at most 5 ticks at a time, so players' packets keep being answered.
* More than 2 seconds behind, the backlog is given up: `[Tick] Can't keep up! Is the server overloaded? Running N ms (M ticks) behind`
  (vanilla's behaviour) and the schedule restarts.
* The loop waits for network packets only until the next tick is due (at most 50 ms), so ticks stay on time.
* A tick that takes more than 200 ms is logged (at most every 5 s). An error inside a tick is logged and the server carries on.

## Commands (operators)

* `/tick query`: target rate, TPS over the last 5 seconds, average and maximum ms per tick, how far behind.
* `/tick rate <1-10000>`: change the speed (20 is normal); `/tick freeze`, `/tick unfreeze`, `/tick step [n]` (while frozen).
* `/time set <day|noon|sunset|night|midnight|sunrise|ticks>`, `/time add <ticks>`, `/time query <daytime|gametime|day>`.

## Time of day

The server now owns the clock (before, every client ran its own). Game time and the time of day (0-23999: 0 sunrise, 6000 noon, 12000 sunset,
18000 midnight) advance every tick and are sent to a player when they join (SetTime) and every 10 seconds. They are saved in
`<world>/tick_state.txt` (every 30 s of game time and at shutdown); a new world starts from the map's `level.dat` (`currentTick`, `Time`).

`daylight-cycle` in `server.properties`: `auto` (default) follows the map's `dodaylightcycle` gamerule (on when the map has none),
`true` always runs the day, `false` stops time (lobbies): the day then stays where it is while game time still counts. When off, players
are told with the `dodaylightcycle` game rule.

Operators can switch it while the server runs with `/gamerule dodaylightcycle true|false`; with `daylight-cycle=auto` the choice
is saved.

## Not covered / not verified

* Random block ticks (crop growth, leaf decay, fire spread) do not exist in this server, so nothing runs them yet;
  new systems should add one `tick()` call to `runOneGameTick` in `LBNet/Server/Server.cpp`.
* `/tick sprint` (run as fast as possible) is not implemented.
* The client receives SetTime and the game rule as written in the protocol notes of this project; not tried with a real client.
