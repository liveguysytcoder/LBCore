# Server console

Type commands straight into the server terminal. **No slash is needed** (`op Steve`, not `/op Steve`).

## Debug logs switch

| Command | Effect |
|---|---|
| `debug on` | Console shows every line (default) |
| `debug off` | Quiet console: only joins, leaves, chat and your console commands |
| `debug` / `debug toggle` | Shows the current state / flips it |

- Start-up default: `debug-logs=true|false` in `server.properties`.
- Quiet mode shows lines tagged `[Join]`, `[Leave]`, `[Chat]`, `[Console]` and `[Server]`.
- `lbcore.log.txt` always keeps **every** line, whatever the console shows. Attach that file to bug reports.

## Commands

| Command | What it does |
|---|---|
| `help` | List the commands |
| `list` | Players online |
| `op <player>` / `deop <player>` | Give / remove operator |
| `ops` | List the operators |
| `ban <player> [reason]` / `unban <player>` (or `pardon`) / `banlist` | Bans |
| `kick <player> [reason]` | Disconnect a player |
| `whitelist add\|remove\|list\|on\|off\|reload [player]` | Whitelist |
| `say <message>` | Message to everybody |
| `tell <player> <message>` (also `msg`, `w`) | Private message |
| `gamemode <mode> [player]`, `give <player> <item> [amount]`, `kill`, `nether`, `end`, `overworld` | Player management |
| `save` | Save all players now |
| `resetworld` | Reset the world to the original map |
| `stop` | Save everything and stop the server |
