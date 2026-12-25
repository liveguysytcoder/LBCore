# Who can join: whitelist, bans, kick, player limit, console

Source: `LBBNet/Server/Access.*` (rules and files), `AccessNet.*` (kicking, refusing, welcome message),
`Console.*` (terminal input), commands in `Commands.cpp`. Tests: `tools/test_access.cpp`.

## server.properties

| key | default | meaning |
|---|---|---|
| `max-players` | `10` | most players online at once (1 to 1000). Operators can still join a full server. |
| `white-list` | `false` | `true`: only players in `whitelist.json` (and operators) can join. (`allow-list` works too.) |
| `server-message` | `Welcome to the server, {player}! Players online: {online}/{max}` | chat message every player gets when they join. `{player}`, `{online}`, `{max}` are filled in, `\n` starts a new line, empty = no message. |

## Files (next to `permissions.json`)

* `whitelist.json`: `[ {"name":"Steve","xuid":"2535..."} ]`
* `banned-players.json`: `[ {"name":"Alex","xuid":"2535...","reason":"...","by":"console","date":"2026-12-19 14:03"} ]`

They are rewritten atomically on every change and read at startup. You may edit them by hand (only `name` is
needed) and run `/whitelist reload`. A damaged file is kept as `<file>.bad`, the server starts with an empty list and
says so in the log. A name-only entry learns the player's XUID the first time they join, so renaming an account
does not undo a ban or a whitelist entry. Two accounts with the same name are different players once the XUID is known.

## Login order

1. banned: refused (operators too; `/unban` first)
2. whitelist on and not listed: refused (operators are always let in)
3. `max-players` reached: refused (operators are let in)

A refused player sees the reason on the disconnect screen; their connection is closed a second later.

## Commands (operators and the console)

| command | |
|---|---|
| `/kick <player> [reason]` | disconnects a player (selectors work) |
| `/ban <player> [reason]` | bans an online or offline player (name in "quotes" if it has spaces), kicks them if online |
| `/unban <player or xuid>` | lifts a ban (`/pardon` too) |
| `/banlist` | lists the bans |
| `/whitelist add\|remove <player>` | edits the whitelist (online players are added with their XUID) |
| `/whitelist list` / `on` / `off` / `reload` | `on`/`off` last until restart (`white-list=` decides at start); `reload` re-reads both files |
| `/say <message>` | sends a message to everybody |

An operator can only be kicked or banned from the console, and nobody can kick or ban themselves.
In the game's chat put a multi-word reason in quotes (`/ban Steve "griefing the spawn"`); the console does not need that.

## The console

Whatever you type in the terminal runs as an operator command (`help` lists them, `stop` stops the server). Input is
bounded: lines over 1024 characters are ignored, control characters are removed, at most 64 lines wait and 20 run per
game-loop round, a command that fails is reported and the server carries on, and if the terminal closes the server keeps
running without a console. Every console command is logged as `[Console] > ...`.

## Limits

Names and XUIDs are what the client claims in its login. Make sure the server is running with Xbox authentication
checked (see the login log: "Xbox Authenticated") before relying on the whitelist or bans against determined people.
There is no IP ban.
