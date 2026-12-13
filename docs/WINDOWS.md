# LBCore on Windows 10 / 11 (64-bit)

> **Status:** the Windows port was written without access to a Windows PC. Nothing here has been
> run on Windows yet. The GitHub Actions job `.github/workflows/windows.yml` builds and smoke-tests
> it; see `CHANGELOG_WINDOWS.md` for what to check in its log. If a step below fails, that is a bug
> in this guide or the port, not something you did wrong - please report the exact message.

## 1. I only want to run the server

Use the zip `LBCore-windows-x64.zip` (built by the GitHub Actions job, or by section 3).

1. Right-click the zip > **Properties** > tick **Unblock** (if shown) > OK. Then extract it to a
   folder you can write to, e.g. `C:\LBCore`. Not inside the zip, not in `C:\Program Files`.
2. Double-click `start.bat`. (Double-clicking `LBCore.exe` also works; `start.bat` just keeps the
   window open when something goes wrong.)
3. Open the ports (section 5), then in Minecraft: *Servers > Add Server*, address = this PC, port `19132`.

Stop the server by typing `stop`, pressing Ctrl+C, or closing the window. All three save the
players first. Closing the window gives the server about 5 seconds, which is Windows' limit.

Everything the server writes goes into the folder of `LBCore.exe`: `server.properties`, `worlds\`,
`nethernet_identity.pem` (back it up), `permissions.json`, `lbcore.log.txt`. To start LBCore in a
different working directory on purpose, set the environment variable `LBCORE_KEEP_CWD=1`.

## 2. Install the build tools (once)

1. **Visual Studio Build Tools 2022** (free): https://visualstudio.microsoft.com/downloads/ >
   *Tools for Visual Studio* > *Build Tools for Visual Studio 2022*. In the installer tick
   **Desktop development with C++** (the defaults inside it are fine: MSVC v143, Windows 10/11 SDK,
   C++ CMake tools).
2. **Git**: https://git-scm.com/download/win (defaults are fine).
3. **CMake 3.21 or newer**: https://cmake.org/download/ > *Windows x64 Installer* > on the
   "Add CMake to PATH" page choose *for the current user*. (The copy inside Build Tools is also
   fine if it is 3.21+, but it is not on PATH in a normal PowerShell.)
4. **vcpkg** (the C++ package manager). In PowerShell:

   ```powershell
   git clone https://github.com/microsoft/vcpkg.git C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat
   setx VCPKG_ROOT C:\vcpkg
   ```

   Close PowerShell and open a new one (so `VCPKG_ROOT` is visible).

## 3. Build

In a new PowerShell, in the project folder:

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
ctest --preset windows-x64-release
powershell -ExecutionPolicy Bypass -File scripts\package.ps1
```

* The first `cmake --preset ...` downloads and compiles OpenSSL, zlib and libdatachannel (vcpkg,
  reads `vcpkg.json`) and downloads leveldb-mcpe (git, needs internet). It takes a long time the
  first time; later runs are fast.
* The program is `build\windows-x64-release\Release\LBCore.exe`; `package.ps1` makes
  `dist\LBCore-windows-x64.zip`.
* **Which "static" triplet?** `x64-windows-static` (the default preset) links the libraries AND the
  C runtime into the exe, so no DLLs are needed on the player's PC. The name `x64-windows-static-md`
  means static libraries but a *dynamic* C runtime: the exe then needs the "Microsoft Visual C++
  Redistributable (x64)" installed. If you really want that one, use
  `--preset windows-x64-release-md` in all three commands.

## 4. Run it

See section 1. First start: the server writes a default `server.properties`; edit it (put your own
gamertag in `operators=`) and restart. UTF-8 names (accents, other alphabets) display correctly in
Windows Terminal (Windows 11 default) and need a font with those characters in the old console
window. Use ASCII for `level-name`.

## 5. Firewall

LBCore needs **two** inbound ports (defaults both 19132):

| What | Protocol | `server.properties` |
| --- | --- | --- |
| Signaling (players contact this first) | **TCP** | `port` |
| Game traffic (WebRTC) | **UDP** | `webrtc-port` (to `webrtc-port-end`) |

Run `scripts\firewall.ps1` (it is in the zip root as `firewall.ps1`):

```powershell
powershell -ExecutionPolicy Bypass -File .\firewall.ps1
```

**This script needs Administrator rights.** If you start it as a normal user it asks Windows for
them (UAC prompt) and continues in an elevated window. It reads the ports from `server.properties`,
replaces any earlier "LBCore" rules, and `-Remove` deletes them. By default the rules apply to
all network types (`-NetworkProfile Private,Domain` limits that). `start.bat` and `LBCore.exe`
need no special rights. The first time `LBCore.exe` starts Windows may also pop up its own
"allow access" dialog; either way works.

Players on **other networks** (the internet) additionally need port forwarding on your router
(TCP + UDP, same numbers) and your public IPv4 in `public-ip=`. Players on your home Wi-Fi need
only the firewall rules.

## 6. "Windows protected your PC" (SmartScreen)

`LBCore.exe` is not code-signed (a certificate costs money), so SmartScreen warns about any new
unsigned program. If you got the zip from a source you trust, or built it yourself: click
**More info > Run anyway**. Unblocking the zip before extracting (section 1, step 1) usually avoids
the warning for the files inside. Do not turn SmartScreen off. A virus scanner may also flag a
fresh unsigned exe; building it yourself is the way to be sure what you are running.

## 7. Playing on the same PC (Minecraft from the Microsoft Store)

The Microsoft Store (UWP) edition of Minecraft is blocked by Windows from connecting to servers on
the **same PC** ("loopback" traffic). Symptom: the server works for friends and other devices but
you cannot join from the PC that hosts it. Fix, once, in a command prompt **run as Administrator**:

```bat
CheckNetIsolation LoopbackExempt -a -n="Microsoft.MinecraftUWP_8wekyb3d8bbwe"
```

* This **only matters when hosting and playing on one PC.** Other devices and other PCs need
  nothing. It changes nothing about the firewall steps above.
* Check it: `CheckNetIsolation LoopbackExempt -s`. Undo it:
  `CheckNetIsolation LoopbackExempt -d -n="Microsoft.MinecraftUWP_8wekyb3d8bbwe"`.
* The Preview edition has another package name (`Microsoft.MinecraftWindowsBeta_8wekyb3d8bbwe`).
* Newer builds of Minecraft for Windows are not UWP apps and may not need this at all; if you can
  already join, do nothing. (The package names above come from general Minecraft documentation,
  not from a test on this server.)

## 8. Troubleshooting

| Problem | Try |
| --- | --- |
| Window closes immediately | Start with `start.bat`; read `lbcore.log.txt`. |
| `cannot listen on TCP ...` | Another program uses the port: change `port=` or close it (`netstat -ano \| findstr :19132`). |
| Friends cannot join, you can | Section 5: firewall script, then router port forwarding + `public-ip=`. |
| You cannot join from the same PC | Section 7. |
| `cmake --preset` says `VCPKG_ROOT`/toolchain not found | New PowerShell after `setx VCPKG_ROOT C:\vcpkg`. |
| Running scripts is disabled | Use the `powershell -ExecutionPolicy Bypass -File ...` form shown above. |
| Server freezes when you click in the window | Fixed (QuickEdit is switched off); in the old console window select text via right-click menu > Mark. |
