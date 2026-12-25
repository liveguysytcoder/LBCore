#include "../Server/Tick.h"
#include "../Server/Experience.h"
#include "../Server/AccessNet.h"
#include "ResourcePackClientResponsePacket.h"
#include "Multiplayer.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "ResourcePackStackPacket.h"
#include "StartGamePacket.h"
#include "JigsawStructureDataPacket.h"
#include "VoxelShapesPacket.h"
#include "LevelChunkPacket.h"
#include "NetworkChunkPublisherUpdatePacket.h"
#include "PlayStatusPacket.h"
#include "InventoryContentPacket.h"
#include "AvailableActorIdentifiersPacket.h"
#include "BiomeDefinitionListPacket.h"
#include "CreativeContentPacket.h"
#include "CraftingDataPacket.h"
#include "SetSpawnPositionPacket.h"
#include "UpdateAttributesPacket.h"
#include "PlayerListPacket.h"
#include "TrimDataPacket.h"
#include "SetTimePacket.h"
#include "GameRulesChangedPacket.h"
#include "LevelEventPacket.h"
#include "SetPlayerGameTypePacket.h"
#include "GameMode.h"
#include "UpdatePlayerGameTypePacket.h"
#include "UpdateAbilitiesPacket.h"
#include "SetEntityDataPacket.h"
#include "TextPacket.h"
#include "AvailableCommandsPacket.h"
#include "ItemRegistryPacket.h"
#include <iostream>

using namespace std;

void handleResourcePackClientResponse(int sock, sockaddr_in clientAddr, ClientState& state,
                                       const vector<uint8_t>& data, size_t offset) {
    if (offset >= data.size()) {
        cout << "[ResourcePackClientResponse] Packet too short for status, dropping\n";
        return;
    }
    auto status = static_cast<ResourcePackResponseStatus>(readUByte(data, offset));

    // Only present when status == SendPacks: a list of pack ids the client
    // wants downloaded. We never offer any packs, so this should never
    // actually happen — but a real client could still send an empty list
    // here, so read (and discard) it defensively to keep offset sane for
    // anyone parsing further, rather than assuming the field is absent.
    if (status == ResourcePackResponseStatus::SendPacks && offset + 2 <= data.size()) {
        uint16_t packCount = readUShort(data, offset);
        for (uint16_t i = 0; i < packCount && offset < data.size(); i++) {
            readString(data, offset);
        }
    }

    switch (status) {
        case ResourcePackResponseStatus::Refused:
            cout << "[ResourcePackClientResponse] Refused — disconnecting isn't implemented "
                    "yet, but the client has declined to continue\n";
            break;

        case ResourcePackResponseStatus::SendPacks:
            // We have no packs to send; nothing to do but wait for the
            // client to re-check and report HaveAllPacks.
            cout << "[ResourcePackClientResponse] SendPacks requested, but no packs are served\n";
            break;

        case ResourcePackResponseStatus::HaveAllPacks:
            cout << "[ResourcePackClientResponse] HaveAllPacks\n";
            // Guard against resending ResourcePacksStack if the resource
            // pack stage (and everything after it — StartGame,
            // ItemRegistry, ...) has already completed. A real client can
            // apparently send a second HaveAllPacks after already
            // receiving StartGame+ItemRegistry (confirmed: this isn't a
            // frame-ordering artifact — the Reliable-Ordered delivery fix
            // in PacketHandler.cpp still shows this as a genuine second,
            // later message, not a reordered one). Resending
            // ResourcePacksStack at that point — telling an already-mid-
            // spawn client to go back to resource-pack negotiation — is
            // protocol-nonsensical and could plausibly be what confuses a
            // real client into giving up. Once startGameSent is true,
            // there's nothing useful to do with a stray HaveAllPacks;
            // just acknowledge it in the log and otherwise ignore it.
            if (state.startGameSent) {
                cout << "[ResourcePackClientResponse] Stage already complete "
                        "(StartGame already sent) — ignoring stray HaveAllPacks, "
                        "NOT resending ResourcePacksStack\n";
                break;
            }
            sendResourcePacksStack(sock, clientAddr, state);
            break;

        case ResourcePackResponseStatus::Completed:
            // Resource pack stage is done per a real client response.
            cout << "[ResourcePackClientResponse] Completed — resource pack stage done\n";
            completeResourcePackStageAndStartGame(sock, clientAddr, state);
            break;
    }
}

void completeResourcePackStageAndStartGame(int sock, sockaddr_in clientAddr, ClientState& state) {
    // Guard against sending this twice — see the comment on
    // ClientState::startGameSent in Clients.h for why that's possible now.
    if (state.startGameSent) {
        cout << "[StartGame] Already sent for this client, skipping duplicate trigger\n";
        return;
    }
    state.startGameSent = true;

    // StartGame (+ ItemRegistry, sent from inside sendStartGame itself) is
    // ALL that happens here. A real Dragonfly capture (packet-logger_log.txt)
    // was checked directly, packet-by-packet, and confirmed that every
    // other definition/world/inventory packet this project sends
    // (AvailableActorIdentifiers, the real BiomeDefinitionList, CraftingData,
    // SetSpawnPosition, UpdateAttributes, chunks, NetworkChunkPublisherUpdate,
    // InventoryContent, ...) is actually sent AFTER PlayStatus(PlayerSpawn)
    // in the real sequence, not before it — an earlier pass of this file
    // had all of that here, which was wrong. See sendSpawnSequence() below
    // for the corrected, capture-verified order.
    // A real Dragonfly capture (packet-logger_log.txt) showed two empty
    // packets sent right before StartGame that this project was previously
    // missing entirely: JigsawStructureData then VoxelShapes, in that
    // order. An earlier pass here incorrectly believed VoxelShapes wasn't
    // a real packet and removed it -- the Dragonfly capture disproves
    // that; both are real, currently-used packet IDs (313 and 337) that a
    // working server sends at exactly this point in the handshake.
    cout << "[StartGame] Sending JigsawStructureData (empty)\n";
    sendJigsawStructureData(sock, clientAddr, state);

    cout << "[StartGame] Sending VoxelShapes (empty)\n";
    sendVoxelShapes(sock, clientAddr, state);

    cout << "[StartGame] Sending StartGame\n";
    sendStartGame(sock, clientAddr, state);
}

void sendSpawnSequence(int sock, sockaddr_in clientAddr, ClientState& state) {
    // Full post-RequestChunkRadius sequence, reconstructed by reading a
    // real Dragonfly server capture (packet-logger_log.txt) packet by
    // packet, not by guessing from gophertunnel's minimal built-in
    // handler (which only covers 4 of these — gophertunnel is a low-level
    // library; Dragonfly is a full game server built on top of it that
    // sends a lot more from its own application layer). Numbers below are
    // that capture's packet indices, for anyone diffing against it again:
    //   #7  ChunkRadiusUpdated        -- sent by the caller in PacketHandler.cpp
    //   #8  BiomeDefinitionList EMPTY
    //   #9  PlayStatus(PlayerSpawn)
    //   === SPAWNED ===
    //   #10 CreativeContent EMPTY
    //   #12 BiomeDefinitionList REAL (87 entries — #11 was a duplicate
    //        empty ItemRegistry, skipped, see note at the end of this
    //        function for everything intentionally left out)
    //   #14 CraftingData
    //   #15 TrimData
    //   #16 UpdateAttributes
    //   #21 SetTime
    //   #22 GameRulesChanged
    //   #23-24 LevelEvent (StopRain, StopThunder)
    //   #25 SetSpawnPosition
    //   #26 NetworkChunkPublisherUpdate
    //   #27 AvailableActorIdentifiers
    //   #28 SetPlayerGameType
    //   #29 UpdateAbilities
    //   #30 UpdatePlayerGameType
    //   #31 SetEntityData
    //   #32-35 InventoryContent (this project sends 3 windows, not 4 — see note)
    //   #36 Text (join message)
    //   #37 AvailableCommands EMPTY
    //   #39 LevelChunk (chunk streaming starts)
    if (state.spawnSequenceSent) {
        cout << "[Spawn] Already sent for this client, skipping duplicate trigger\n";
        return;
    }
    state.spawnSequenceSent = true;

    // NOTE: no longer sending an empty BiomeDefinitionList here. A real
    // Dragonfly capture against a modern (1.26.40) client via
    // bedrock-protocol shows it going straight from ChunkRadiusUpdated to
    // PlayStatus(PlayerSpawn) -- NO empty BiomeDefinitionList in between at
    // all. That empty packet exists purely for pre-1.21.80 client
    // compatibility (their achievement system assumes all biomes are
    // present); Dragonfly is version-aware enough to skip it for anything
    // newer, which this project wasn't. This project's target (1.26.45) is
    // well past that cutoff, so sending it unconditionally was itself the
    // deviation from a real server, not the fix.
    sendPlayStatus(sock, clientAddr, state, PlayStatusType::PlayerSpawn);
    sendCreativeContent(sock, clientAddr, state); // EMPTY here -- matches gophertunnel's handshake default exactly
    // -- Phase 1 ends here. -----------------------------------------------
    // The working reference (gophertunnel/Dragonfly) sends nothing but
    // PlayerSpawn and CreativeContent at this point and then WAITS for the
    // client's SetLocalPlayerAsInitialised before sending anything else
    // (Dragonfly's StartGame blocks on it). This server used to send ~40
    // more packets straight away, including a second full 1,934-item
    // ItemRegistry (the reference's second registry carries only custom
    // items, i.e. is empty), and the real client never sent
    // SetLocalPlayerAsInitialised -- it aborted somewhere inside that burst.
    // Splitting the sequence like the reference makes the failure point
    // observable and removes the duplicates: the second ItemRegistry and
    // second CreativeContent are no longer sent.
    cout << "[Spawn] Phase 1 sent (PlayerSpawn + CreativeContent); holding the rest until "
            "SetLocalPlayerAsInitialised (or the first PlayerAuthInput)\n";
    flushGamePackets(sock, clientAddr, state);
}

void sendSpawnSequencePhase2(int sock, sockaddr_in clientAddr, ClientState& state, const char* trigger) {
    if (state.spawnPhase2Sent) return;
    state.spawnPhase2Sent = true;

    // Real Dragonfly source splits into two stages once
    // SetLocalPlayerAsInitialised unblocks conn.StartGameContext():
    //   (1) session.go Config.New()
    //   (2) session.go Session.Spawn()
    // RESTORED: stage (1) was removed during an earlier bisection test
    // (isolating stage (2) alone to narrow down a different bug) and that
    // removal was never reverted afterward -- leaving every real build
    // since missing the movement-speed attribute, the real (non-empty)
    // creative inventory, crafting/trim/biome data, and the player-list
    // entry entirely. Restored here, in Dragonfly's real order.
    cout << "[Spawn] Phase 2 released by: " << trigger << "\n";

    // Stage (1): session.go Config.New(), in this exact order.
    sendEmptyItemRegistry(sock, clientAddr, state);        // 2nd ItemRegistry (custom items only)
    sendBiomeDefinitionList(sock, clientAddr, state);      // sendBiomes() -- the real 87-entry one
    sendCreativeContentWithItems(sock, clientAddr, state); // CreativeContent, 2nd time, REAL items now
    sendCraftingData(sock, clientAddr, state);             // sendRecipes()
    sendEmptyTrimData(sock, clientAddr, state);            // sendArmourTrimData()
    sendUpdateAttributesSpeed(sock, clientAddr, state, 0.1f); // SendSpeed(0.1)
    sendSetTime(sock, clientAddr, state, ticking::dayTime());   // the server's clock, not each client's own
    if (!ticking::daylightCycle()) sendGameRulesChanged(sock, clientAddr, state, "dodaylightcycle", true, false);
    sendPlayerListAdd(sock, clientAddr, state);            // this player's own PlayerList entry

    // Stage (2): session.go Session.Spawn() -- SendHealth, SendExperience,
    // SendFood -- 3 DIFFERENT UpdateAttributes
    // sends, not repeats of the same one.
    sendUpdateAttributesHealth(sock, clientAddr, state, state.vit.health, state.vit.maxHealth, /*absorption*/0.0f);
    experience::sanitize(state);
    sendUpdateAttributesExperience(sock, clientAddr, state, state.xpLevel, experience::progress(state));
    state.xpSentLevel = state.xpLevel; state.xpSentProgress = experience::progress(state);
    sendUpdateAttributesFood(sock, clientAddr, state, state.vit.food, state.vit.saturation, /*exhaustion*/0.0f);
    state.vit.sentHealth = state.vit.health; state.vit.sentFood = state.vit.food; state.vit.sentSaturation = state.vit.saturation;
    state.vit.graceTicks = 60;      // three seconds without damage after joining

    // chunkLoader.Move(tx, pos) -- queues the player's chunk area to load,
    // sends NO packet itself. This project's equivalent: mark the player
    // spawned (below, inside announcePlayerJoined) so streamChunksAround()
    // -- called from PlayerAuthInputPacket.cpp on every input tick, this
    // project's closest match to Dragonfly's 20-tick-per-second ticker --
    // starts sending chunks a few at a time from here on, instead of all
    // at once. See Multiplayer.cpp for that (rewritten) function; this is
    // also where the FIRST NetworkChunkPublisherUpdate now comes from,
    // matching sendChunks() sending it only once the tracked chunk
    // position changes (which it does, the very first time it runs, from
    // its unset initial state).
    sendAvailableActorIdentifiers(sock, clientAddr, state); // sendAvailableEntities()

    // SetGameMode() -- confirmed to call these two together, in exactly
    // this order (SetPlayerGameType, then UpdateAbilities via
    // SendAbilities).
    sendSetPlayerGameType(sock, clientAddr, state, state.gameMode); // this player's own mode, matches StartGame
    sendUpdateAbilities(sock, clientAddr, state);

    // MobEffect would go here (once per active effect) -- skipped, this
    // project has no effects system yet, so there's nothing to send.

    sendSetEntityData(sock, clientAddr, state); // ViewEntityState()

    // sendInv() x4, in exactly this order (inventory, ui, offhand, armour).
    sendInventoryContent(sock, clientAddr, state, InventoryWindowId::Inventory);
    sendInventoryContent(sock, clientAddr, state, InventoryWindowId::UI);
    sendInventoryContent(sock, clientAddr, state, InventoryWindowId::OffHand);
    sendInventoryContent(sock, clientAddr, state, InventoryWindowId::Armor);

    sendJoinMessage(sock, clientAddr, state, state.displayName); // the join chat message
    sendAvailableCommands(sock, clientAddr, state); // not part of the real join sequence, kept as a harmless extra

    announcePlayerJoined(state); // multiplayer: introduce this player to others (and vice versa); sets state.spawned = true
    sendServerMessage(state);    // server-message= from server.properties

    // No chunk-send loop here anymore -- see streamChunksAround() in
    // Multiplayer.cpp, now called every PlayerAuthInput tick and capped
    // to a few new chunks per call, instead of a single burst here.

    flushGamePackets(sock, clientAddr, state);
}
