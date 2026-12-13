# Termux test plan (5 steps, about 5 minutes after the build)

Run on the phone, in Termux, after `pkg install cmake clang make git openssl zlib curl`.
Steps 3 and 5 need a second Termux session for step 3 (swipe in from the left edge -> New session).

1. **Build** (first build takes a long time):

   ```sh
   cd ~/LBCore && termux-wake-lock && cmake -S . -B build && cmake --build build -j2
   ```
   Pass: it ends without `Error` and `build/LBCore` exists.

2. **Start** (leave this session open):

   ```sh
   mkdir -p ~/lbcore && cp ~/LBCore/build/LBCore ~/lbcore/ && cd ~/lbcore && ./LBCore
   ```
   Pass: the log shows `[READY] Join with Add Server ...`.

3. **Check the join endpoint** (second session):

   ```sh
   curl -s http://127.0.0.1:19132/v1/join
   ```
   Pass: JSON such as `{"name":"LBCore Bedrock Server","level":"World","protocol":2259,...,"players":0,...}`.

4. **Join from Minecraft** (another device on the same Wi-Fi): Play -> Servers -> Add Server -> the phone's IP (Settings -> Wi-Fi -> your network), port 19132. Join, walk a few steps, place or break a block, move an item in the inventory. Leave the game running (still connected).
   Pass: you spawn in; the Termux log shows `Data channel open` and no `[ERROR]`.

5. **Stop with Ctrl+C in session 1, then check what was saved** (run in the same folder, before starting the server again because the log is cleared at each start):

   ```sh
   echo "exit=$?"; grep -E "Saved .* player|Server stopped" lbcore.log.txt; ls -l --time-style=full-iso worlds/World/players worlds/World/block_edits.bin worlds/World/db | head -20; date
   ```
   Pass: `exit=0`; the log has `[PlayerData] Saved 1 player(s)` and `[INFO] Server stopped.`; the `.dat` file under `players/` (and `block_edits.bin` if you changed a block) has a time within a few seconds of `date`.
   (`worlds/World` is the default; it is `worlds/<level-name>` if you changed `level-name`.)

Final proof of persistence (optional, repeats steps 2 and 4): start `./LBCore` again and join. You should appear where you left, with your inventory, and the changed block should still be changed.
