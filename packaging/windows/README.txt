LBCore - Minecraft Bedrock dedicated server (protocol 2259 / Minecraft 26.70)
Windows 10 / Windows 11, 64-bit

HOW TO RUN
  1. Unzip this folder somewhere you can write to (for example C:\LBCore or your Desktop).
     Do NOT run it from inside the zip, and avoid "C:\Program Files".
  2. Double-click start.bat (recommended: the window stays open if something goes wrong)
     or LBCore.exe.
  3. Everything the server creates is stored next to LBCore.exe:
       server.properties, worlds\, nethernet_identity.pem, permissions.json, lbcore.log.txt
     Back up worlds\ and nethernet_identity.pem (players trust that key).
  4. To stop: type  stop  in the window, press Ctrl+C, or close the window.
     All three save the players first. Closing the window gives the server about 5 seconds.

PORTS (edit server.properties, then restart)
  TCP  port          (default 19132)   players contact this first
  UDP  webrtc-port   (default 19132)   the game itself
  Windows Firewall:  powershell -ExecutionPolicy Bypass -File firewall.ps1
                     (asks for Administrator rights; reads the ports from server.properties)
  Players outside your home network also need port forwarding on your router for the same
  TCP and UDP ports, and your public IPv4 in  public-ip=  in server.properties.

JOINING FROM THE SAME PC
  Minecraft from the Microsoft Store (UWP version) can be blocked from connecting to a server
  on the same PC. See docs\WINDOWS.md ("Playing on the same PC").

MORE
  docs\WINDOWS.md           full guide, including the Windows SmartScreen warning
  licenses\                 license texts of LBCore's components
