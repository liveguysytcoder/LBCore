# Building and running LBCore on Linux

Targets: x86-64 and ARM64 (aarch64: Raspberry Pi 4/5 with a 64-bit OS, Ampere and other ARM cloud VMs), on Ubuntu 22.04 / 24.04, Debian 12, Fedora and Arch. You need a C++17 compiler (GCC 11+ or Clang 14+) and CMake 3.14+.

## 1. Install the build tools

zlib and OpenSSL 3 come from the system. libdatachannel and Mojang's leveldb-mcpe fork are downloaded and built by CMake (`LBCORE_FETCH_DEPS=ON`, the default), so `git` and internet access are needed the first time you configure.

Ubuntu 22.04 / 24.04, Debian 12:

```sh
sudo apt update
sudo apt install -y build-essential cmake git pkg-config libssl-dev zlib1g-dev curl
```

Fedora:

```sh
sudo dnf install -y gcc-c++ make cmake git pkgconf-pkg-config openssl-devel zlib-devel curl
```

Arch:

```sh
sudo pacman -S --needed base-devel cmake git openssl zlib curl
```

## 2. Build

From the project root:

```sh
cmake -S . -B build -DLBCORE_LEVELDB_COMMIT=<40-character commit hash>
cmake --build build -j"$(nproc)"
```

(Use `-j2` on a Pi with 2 GB of RAM or less.)

`LBCORE_LEVELDB_COMMIT` is the exact commit of the Amulet-Team/leveldb-mcpe fork that gets built, so that every machine uses identical leveldb sources. CMake refuses to fetch leveldb without it. Which hash to use:

- The commit your working Termux build was made from: `git -C ~/leveldb-mcpe rev-parse HEAD`. This is the safest choice, because it is known to read and write your existing worlds.
- Otherwise the current head: `git ls-remote https://github.com/Amulet-Team/leveldb-mcpe.git refs/heads/master`.

Once you have settled on one, put it in `CMakeLists.txt` as the default (the `LBCORE_LEVELDB_COMMIT` line near the top) and the `-D` is no longer needed.

Other options:

| Option | Meaning |
| --- | --- |
| `-DLBCORE_FETCH_DEPS=OFF` | Never download anything; fail if libdatachannel or leveldb-mcpe is not installed. |
| `-DLEVELDB_ROOT=/path/to/leveldb-mcpe` | Use your own leveldb-mcpe build (a checkout with `build/`, or an install prefix with `lib/`). Used on Termux. |
| `-DCMAKE_PREFIX_PATH=/path/to/prefix` | Look for libdatachannel / leveldb-mcpe in that prefix first. |
| `-DLBCORE_LIBDATACHANNEL_TAG=v0.22.6` | libdatachannel release to fetch (0.22.3 or newer). |
| `-DLBCORE_BUILD_TESTS=OFF` | Do not build the unit test. |

The build type defaults to Release. Compiler warnings are on; OpenSSL 3 will likely report deprecation warnings for the EC key functions, which is expected.

Run the tests and the smoke test:

```sh
ctest --test-dir build --output-on-failure
scripts/smoke_test.sh build/LBCore
```

The smoke test starts the server in a temporary directory (TCP/UDP 19132 on 127.0.0.1; set `LBCORE_SMOKE_PORT` to use another port), checks `GET /v1/join`, checks `nethernet_identity.pem` was created, stops the server with SIGINT and checks the exit status is 0.

## 3. Run

The server uses its working directory for everything it writes: `server.properties` (generated on first start), `worlds/`, `nethernet_identity.pem`, `permissions.json` and `lbcore.log.txt`. Start it from the directory where you want those files:

```sh
mkdir -p ~/lbcore && cp build/LBCore ~/lbcore/ && cd ~/lbcore && ./LBCore
```

Stop it with Ctrl+C (SIGINT) or `kill` (SIGTERM); it saves players and the world first. Console commands (`op <name>`, `list`, `save`, `stop`, ...) can be typed into the terminal.

## 4. Ports

| Purpose | Protocol | Setting in `server.properties` | Default |
| --- | --- | --- | --- |
| Signaling (HTTP, clients call this first) | **TCP** | `port` | 19132 |
| Game traffic (WebRTC) | **UDP** | `webrtc-port` (to `webrtc-port-end`) | 19132 |

With `webrtc-port` equal to `webrtc-port-end`, every player shares one UDP port. If you make `webrtc-port-end` larger, each connection takes one port from that range, so open the whole range:

```properties
port=19132
webrtc-port=19132
webrtc-port-end=19132
# Required when the machine is behind NAT or the VPS only knows a private address:
public-ip=203.0.113.10
```

Open **both** TCP 19132 and UDP 19132. Cloud providers (Oracle/Ampere, AWS, Hetzner, ...) have their own security groups that must allow the same ports in addition to the host firewall.

ufw (Ubuntu/Debian):

```sh
sudo ufw allow 19132/tcp
sudo ufw allow 19132/udp
# with a UDP range, e.g. webrtc-port=19132, webrtc-port-end=19151:
# sudo ufw allow 19132:19151/udp
```

firewalld (Fedora):

```sh
sudo firewall-cmd --permanent --add-port=19132/tcp
sudo firewall-cmd --permanent --add-port=19132/udp
# range: sudo firewall-cmd --permanent --add-port=19132-19151/udp
sudo firewall-cmd --reload
```

## 5. Run as a non-root user with systemd

The ports are above 1024, so the server never needs root.

```sh
sudo useradd --system --create-home --home-dir /var/lib/lbcore --shell /usr/sbin/nologin lbcore
sudo install -D -m 755 build/LBCore /opt/lbcore/LBCore
sudo install -d -o lbcore -g lbcore /var/lib/lbcore
```

Create `/etc/systemd/system/lbcore.service`:

```ini
[Unit]
Description=LBCore Minecraft Bedrock server
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=lbcore
Group=lbcore
WorkingDirectory=/var/lib/lbcore
ExecStart=/opt/lbcore/LBCore
StandardInput=null
Restart=on-failure
RestartSec=5
TimeoutStopSec=30
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
```

Then:

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now lbcore
systemctl status lbcore
journalctl -u lbcore -f          # live log; the same text is in /var/lib/lbcore/lbcore.log.txt
```

`/var/lib/lbcore` holds `server.properties` and the worlds: edit it as root or `sudo -u lbcore`, then `sudo systemctl restart lbcore`. `Restart=on-failure` restarts the server after a crash but not after `systemctl stop` (exit status 0). Because the service has no console, make yourself an operator with `operators=<gamertag>` in `server.properties`.

To update: build the new binary, `sudo install -m 755 build/LBCore /opt/lbcore/LBCore`, `sudo systemctl restart lbcore`.

## 6. Termux (Android)

Step-by-step guide for beginners: [ANDROID.md](ANDROID.md). In short, it is the same CMakeLists; use `-j2`, and if CMake cannot download leveldb-mcpe, build it yourself and point CMake at it:

```sh
cmake -S . -B build -DLEVELDB_ROOT=$HOME/leveldb-mcpe
cmake --build build
```

## Verification status

The CMake changes, the Linux install commands and the systemd unit were written without access to a machine with CMake, OpenSSL headers, network access or an ARM64 host; see the changelog delivered with this file for exactly what was and was not run.
