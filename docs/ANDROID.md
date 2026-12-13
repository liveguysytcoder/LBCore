# Running LBCore on Android (Termux)

This guide takes you from a fresh phone to a running server. You need an aarch64 (64-bit ARM) phone, which is nearly every Android phone from the last few years, about 2 GB of free storage and a Wi-Fi connection. No root is needed.

## 1. Install Termux from F-Droid

Do **not** use the Google Play version of Termux. It is years out of date and cannot install packages any more.

1. Open <https://f-droid.org/packages/com.termux/> in your phone's browser and download the APK (or install the F-Droid app and search for "Termux").
2. Allow "install unknown apps" for your browser when Android asks, then install it.
3. Open Termux. Wait until the first-run setup finishes and you get a `$` prompt.

## 2. Install the tools

```sh
pkg update -y && pkg upgrade -y
pkg install -y cmake clang make git openssl zlib curl tmux
```

If `pkg` asks about replacing a configuration file, press Enter to keep the default.

## 3. Get the code and build it

Do everything in the Termux home directory (`~`). Do **not** use `/sdcard` or "Downloads": Android does not allow programs to run from shared storage.

```sh
cd ~
git clone <the LBCore repository URL> LBCore
cd LBCore
termux-wake-lock
cmake -S . -B build
cmake --build build -j2
```

Notes:

- The first `cmake -S . -B build` downloads and configures two libraries (libdatachannel and Mojang's leveldb-mcpe fork) from GitHub, so it needs internet. The first build builds them too and takes a long time (expect tens of minutes on a phone). Keep the screen on or `termux-wake-lock` active while it runs.
- `-j2` limits the build to two parallel jobs so the phone does not run out of RAM. If the build stops with `Killed`, `clang: error: ... signal 9` or Termux closes, run the same build command again with `-j1`; it continues where it stopped.
- If you unpacked a zip instead of cloning, `cd` into the folder that contains `CMakeLists.txt`.
- When it finishes, the program is `build/LBCore`.

### If downloading the libraries fails

Check that `git clone https://github.com/paullouisageneau/libdatachannel.git` works from Termux (Ctrl+C once you see it start). If GitHub is blocked or slow for you, you can fetch the libraries by hand.

**leveldb-mcpe (manual build):**

```sh
cd ~
git clone https://github.com/Amulet-Team/leveldb-mcpe.git
cd leveldb-mcpe
git checkout 4846fc72c7eda860b1bcf6efc58920a9273da928   # the commit CMakeLists.txt uses by default
cmake -S . -B build -DBUILD_SHARED_LIBS=OFF
cmake --build build -j2
cd ~/LBCore
cmake -S . -B build -DLEVELDB_ROOT=$HOME/leveldb-mcpe
```

LBCore tests the library it finds: only Mojang's fork is accepted, ordinary `libleveldb` is rejected on purpose, because worlds need the fork's zlib compression. If the fork's own build needs extra options, run `cmake -S . -B build -LH` inside it to see them.

**libdatachannel:** there is no extra manual path that has been tested. Retry later or from another network. If you already have it installed somewhere, pass `-DCMAKE_PREFIX_PATH=<that prefix>`.

## 4. Run it

Run the server from its own folder in the home directory, so that its files (settings, worlds, log) stay together and are easy to back up:

```sh
mkdir -p ~/lbcore
cp ~/LBCore/build/LBCore ~/lbcore/
cd ~/lbcore
./LBCore
```

On the first start it creates `server.properties`, `worlds/`, `nethernet_identity.pem` and `lbcore.log.txt` in that folder. When you see `[READY] Join with Add Server ...` it is running.

### Typing commands

The Termux window is the server console. Type a command and press Enter:

| Command | What it does |
| --- | --- |
| `list` | Show who is online |
| `op <name>` / `deop <name>` | Give or remove operator rights |
| `gamemode <mode> <player>` | Change a player's game mode |
| `give <player> <item> [amount]` | Give items |
| `save` | Save all online players now |
| `stop` | Save everything and shut down |

To become an operator from the first start, put your gamertag in `server.properties` as `operators=YourName` and restart.

### Stopping

Type `stop`, or press Ctrl+C (Termux: the `CTRL` key in the extra-keys row, then `c`). The server saves players and the world and then exits. Always stop it this way. Closing the Termux session also asks the server to save and stop (that is a SIGHUP), but being killed by Android does not (see the next section).

## 5. Keep it alive

Android aggressively stops background apps. Do all of these:

1. **Wake lock.** Run `termux-wake-lock` (or tap "Acquire wakelock" in the Termux notification). It stops the phone from sleeping the CPU. Run it before starting the server, each time Termux is restarted.
2. **tmux.** It keeps the server running inside Termux if you switch apps, and lets you come back to the console:

   ```sh
   tmux new -s mc          # start a session
   cd ~/lbcore && ./LBCore
   # detach and leave it running: press Ctrl+b, release, then press d
   tmux attach -t mc       # come back later
   ```

3. **Battery optimization off.** Settings -> Apps -> Termux -> Battery -> **Unrestricted** (the wording differs by manufacturer; "Don't optimize" / "No restrictions" mean the same). Also pin or lock Termux in the recent-apps list if your phone maker's battery manager is strict (Xiaomi, Huawei, OnePlus, Samsung "sleeping apps").
4. **Android 12 and newer: the phantom process killer.** Android 12+ kills background child processes (which is what the server is) when an app has more than 32 of them, or when it decides they are not needed. A killed server does not get to save. To switch this off:
   - **Android 14 and newer:** Settings -> System -> Developer options -> **Disable child process restrictions** (turn it on).
   - **Android 12 and 13:** from a computer with adb, or on the phone itself with Wireless debugging (Developer options -> Wireless debugging; in Termux `pkg install android-tools`, then `adb pair <ip:port>` and `adb connect <ip:port>`), run:

     ```sh
     adb shell "/system/bin/device_config set_sync_disabled_for_tests persistent"
     adb shell "/system/bin/device_config put activity_manager max_phantom_processes 2147483647"
     adb shell settings put global settings_enable_monitor_phantom_procs false
     ```

   Developer options are enabled by tapping "Build number" seven times in Settings -> About phone. These settings come from the Termux community and are not specific to LBCore; the exact menus vary by phone.
5. Keep the phone plugged in and cool. A server under load on a phone in a case gets hot.

If the server does get killed, the players are saved every 30 seconds (`autosave-interval` in `server.properties`), so you lose at most that much of a player's progress.

## 6. Find the phone's IP address (LAN)

Easiest: Settings -> Wi-Fi -> tap the network you are connected to (or its gear icon) -> look for **IP address**, e.g. `192.168.1.42`.

From Termux, `ip addr` / `ifconfig` are often blocked on newer Android. A reliable option is the Termux:API add-on: install the **Termux:API** app from F-Droid, then

```sh
pkg install -y termux-api
termux-wifi-connectioninfo
```

and read the `ip` field. Android may ask for a permission the first time.

This is the address other devices on the same Wi-Fi use to reach the server. The address can change when the phone reconnects, so reserve it in your router ("DHCP reservation" / "static lease") if you use port forwarding.

## 7. Join from Minecraft

On a device on the **same Wi-Fi**: Minecraft Bedrock -> Play -> Servers -> **Add Server** -> Server Address: the phone's IP, Port: `19132` -> Save -> join. The server only speaks the new NetherNet protocol (Minecraft 26.60 and newer; the config says 26.70), so the game must be a matching version.

Joining from the same phone that runs the server has not been tested.

## 8. Let friends outside your home join (port forwarding)

The server uses **two** ports, both `19132` by default:

| Purpose | Protocol |
| --- | --- |
| Join request (`port` in `server.properties`) | **TCP** |
| Game data (`webrtc-port`) | **UDP** |

1. Give the phone a fixed LAN IP (router DHCP reservation).
2. In your router's "Port forwarding" page, forward **TCP 19132** and **UDP 19132** to the phone's LAN IP.
3. Find your public IP (open <https://ifconfig.me> on any device on your Wi-Fi) and put it in `server.properties`:

   ```properties
   public-ip=203.0.113.10
   ```

   then restart the server. Without this, remote players are offered only your private address and cannot connect.
4. Friends use your public IP and port 19132 in Add Server.

Things that stop this from working: your internet provider uses CGNAT (the router's WAN address is not the same as your public IP; forwarding is then impossible without a tunnel or VPN), a router firewall, or the phone being on mobile data instead of Wi-Fi. This part has not been tested with real remote players.

## 9. Updating and backups

```sh
cd ~/LBCore && git pull
cmake --build build -j2
cp build/LBCore ~/lbcore/        # stop the server first
```

Back up by copying `~/lbcore/worlds` (stop the server first), e.g. `tar czf ~/lbcore-backup.tar.gz -C ~/lbcore worlds server.properties`. To get the backup off the phone, run `termux-setup-storage` once (this grants access and creates `~/storage`), then `cp ~/lbcore-backup.tar.gz ~/storage/downloads/`.

## Problems

| Symptom | Fix |
| --- | --- |
| `Permission denied` when starting | You are in `/sdcard`. Use `~`. Also `chmod +x LBCore`. |
| Build is `Killed` | Use `-j1`; close other apps. |
| `cannot listen on TCP ... (port already in use?)` | A second LBCore is still running (`pkill LBCore` or `tmux attach`), or change `port` in `server.properties`. |
| Players can join on Wi-Fi but not from outside | Section 8: both TCP and UDP, `public-ip`, CGNAT. |
| Server vanishes after a while with the screen off | Section 5, items 1, 3 and 4. |
