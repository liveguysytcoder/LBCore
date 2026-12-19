<p align="center">
  <img src="logo.png" alt="LBCore Logo" width="150">
</p>

<h1 align="center">LBCore</h1>
<p align="center"><b>LiveBedrock Core</b></p>
<p align="center">A from-scratch Minecraft Bedrock Edition server written in C++</p>

<p align="center">
  <a href="https://github.com/liveguysytcoder/LBCore/actions/workflows/build.yml"><img src="https://github.com/liveguysytcoder/LBCore/actions/workflows/build.yml/badge.svg?branch=main" alt="Build"></a>
  <a href="https://github.com/liveguysytcoder/LBCore/releases/latest"><img src="https://img.shields.io/github/v/release/liveguysytcoder/LBCore" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/minecraft-Bedrock%2026.70-black">
  <img src="https://img.shields.io/badge/license-MIT-green">
  <img src="https://img.shields.io/badge/C%2B%2B-17-blue">
</p>

---

# LBCore — LiveBedrock Core

**LBCore** is a Minecraft: Bedrock Edition server built from scratch in modern C++17. It does not use BDS, PocketMine or Nukkit. It handles everything needed to run real Bedrock clients, from the NetherNet (WebRTC) connection up to the game logic.

**Current target:** protocol **2259** (Minecraft **26.70**)

> 📦 **What's new?** See the [Releases](https://github.com/liveguysytcoder/LBCore/releases) page for the changelog of every version.

## Download

Ready-to-run builds for **Windows (x64)**, **Linux (x86_64)** and **Linux (aarch64)** are on the [Releases](https://github.com/liveguysytcoder/LBCore/releases/latest) page. Download, unzip, run.

| Platform | Guide |
|---|---|
| Windows 10 / 11 | [docs/WINDOWS.md](docs/WINDOWS.md) |
| Linux | [docs/LINUX.md](docs/LINUX.md) |
| Android (Termux) | [docs/ANDROID.md](docs/ANDROID.md) |

## Quick start

1. Run `LBCore` (on Windows, double-click `start.bat`).
2. On first start, `server.properties` and your world are created next to the executable.
3. In Minecraft, choose **Add Server**, enter your machine's address, and use port **19132**.

Open **TCP 19132** (signaling) and **UDP 19132** (game data). The server is LAN-only by default. For internet play, set `public-ip` in `server.properties` and forward the same ports on your router.

Type `stop` in the console to save everyone and shut down.

## Configuration

Everything is set in `server.properties`. Edit it and restart, with no recompiling. Every key is explained in the generated file.

More detail on specific systems:

- [Lobby protection](docs/PROTECTION.md)
- [Survival rules](docs/SURVIVAL.md)
- [Water and lava](docs/LIQUIDS.md)

## Building from source

Requires CMake 3.14+, a C++17 compiler, Git, OpenSSL 3 and zlib. CMake downloads leveldb-mcpe and libdatachannel on the first build, so you need an internet connection.

```bash
cmake -S . -B build
cmake --build build -j2
```

This produces `build/LBCore`.

## Project layout

| Folder | What it is |
|---|---|
| `LBNet/` | NetherNet transport (TCP signaling + WebRTC data channels via [libdatachannel](https://github.com/paullouisageneau/libdatachannel)) |
| `LBBNet/` | Bedrock game protocol, world and server logic on top of LBNet |
| `Config/` | `server.properties` loading |
| `Logging/` | Console and file logger |
| `docs/` | Platform guides and system docs |

## Status

LBCore is an active work in progress. Expect missing features and breaking changes between versions. Check the [Releases](https://github.com/liveguysytcoder/LBCore/releases) for what each version includes.

## Donation

If you want to support the project, you can donate here!

- **India (UPI):** `8473890253@slc`
- **International (crypto wallet):** email me at liveguys406@gmail.com and I will send my wallet address.

## License

LBCore is released under the [MIT License](LICENSE). Third-party components are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
