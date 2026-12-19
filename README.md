<p align="center">
  <img src="logo.png" alt="LBCore Logo" width="150">
</p>

<h1 align="center">LBCore</h1>
<p align="center"><b>LiveBedrock Core</b></p>
<p align="center">A from-scratch Minecraft Bedrock Edition server implementation in C++</p>

<p align="center">
  <a href="https://github.com/liveguysytcoder/LBCore/actions/workflows/build.yml"><img src="https://github.com/liveguysytcoder/LBCore/actions/workflows/build.yml/badge.svg?branch=main" alt="Build"></a>
  <img src="https://img.shields.io/badge/minecraft-Bedrock-black">
  <img src="https://img.shields.io/badge/license-MIT-green">
  <img src="https://img.shields.io/badge/C%2B%2B-17-blue">
</p>

---

# LBCore — LiveBedrock Core

**LBCore** is a from-scratch server implementation for **Minecraft: Bedrock Edition**, written in modern C++17. It handles the full stack needed to accept and run real Bedrock clients — from the NetherNet (WebRTC) connection up to game-level logic — without depending on existing server software like BDS, PocketMine, or Nukkit.

## What it does

LBCore is split into two networking layers:

- **LBNet** — the NetherNet transport layer used by Minecraft 26.60 and newer (RakNet is no longer used). Clients connect through TCP signaling, then game data travels over WebRTC data channels (ICE, DTLS, SCTP) using [libdatachannel](https://github.com/paullouisageneau/libdatachannel).
- **LBBNet** — the Bedrock game protocol layer built on top of LBNet, handling login, world state (chunk streaming, spawn position, biome definitions), player state (health, attributes, inventory), and general game rules and packet routing.

Current target: protocol **2259** (Minecraft **26.70**).

Supporting components include:
- **Encryption** — key generation and signing for the server identity and login (via OpenSSL)
- **World storage** — Bedrock-style LevelDB worlds (via the leveldb-mcpe fork)
- **Compression** — packet compression (via zlib)
- **Logging** — a simple tee logger that mirrors console output to a log file per run

## Screenshot

<p align="center">
  <img src="screenshot.jpg" alt="LBCore server running with a connected client" width="700">
</p>

<p align="center"><i>A real Bedrock client connected to LBCore, standing in a server-generated void world.</i></p>

## Status

This is an active, work-in-progress reimplementation of the Bedrock protocol — expect missing features and breaking changes as packet coverage expands.

## Donation

If you want to donate you can donate here! 
Indian people's here or who have UPI payment system
here is my UPI ID
8473890253@slc
If you are a International Person
than you can pay me here through Crypto currency Wallet
if you want my Crypto wallet address to pay, than mail me on liveguys406@gmail.com

## Building

Requires CMake 3.14+, a C++17 compiler, Git, OpenSSL 3, and zlib. CMake downloads leveldb-mcpe and libdatachannel on the first build if they are not installed, so you need internet.

```bash
cmake -S . -B build
cmake --build build -j2
```

This produces `build/LBCore`. Guides: [Linux](docs/LINUX.md), [Windows](docs/WINDOWS.md), [Android (Termux)](docs/ANDROID.md).

## Joining

In Minecraft, use **Add Server** with your machine's address and port **19132**. Open TCP 19132 (signaling) and UDP 19132 (game data). By default the server is for LAN play; for internet play, set `public-ip` in `server.properties`.
