#pragma once
#include "../../LBBNet/Server/StatusEffect.h"
#include "../../LBBNet/World/Dimension.h"
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <array>
#include <cstdint>
#include <functional>
#include <tuple>
#include "../Platform.h"
#include <atomic>

using namespace std;

// All per-connection state for one connected player.
//
// The transport underneath is NetherNet (WebRTC data channels, see
// LBNet/NetherNet/). It already provides reliability, ordering, fragmentation
// and encryption, so -- unlike the old RakNet layer -- there are no sequence
// numbers, ACK/NACK bookkeeping, split buffers or MTU here any more. Only the
// game-level state remains.
//
// Connection identity: the game code passes a `sockaddr_in` around as the
// "handle" of a client (that is how every packet sender is written). For
// NetherNet connections that struct is synthesized: sin_addr is the player's
// real IP (taken from the signaling request) and sin_port carries this
// connection's unique id. See nethernet::connIdToAddr().
struct ClientState {
    std::vector<StatusEffect> effects;   // Server/Effects.h; saved with the player
    float absorption = 0;                // extra hearts from the Absorption effect
    float sentSpeed = -1.0f;             // movement speed last sent because of an effect, -1: none
    bool effectsSynced = false;          // false: the client has to be told its effects again
    uint16_t index = 0;

    // Packet bodies queued via queueGamePacket() (GamePacketSender.cpp),
    // each already length-prefixed, waiting for the next flushGamePackets()
    // call to combine them all into one compressed batch and send it --
    // matching gophertunnel's real bufferedSend/Flush() model instead of
    // sending every packet as its own separate message.
    vector<uint8_t> pendingBatch;

    // Whether NetworkSettings has already been negotiated (compression, etc).
    bool compressionEnabled = false;

    // Identity extracted from the Login packet's certificate chain (see
    // LBBNet/Packets/LoginPacket.h/.cpp). loggedIn stays false until a
    // Login packet with a valid identity token has been processed.
    bool loggedIn = false;
    bool kicked = false;          // refused or kicked: its packets are ignored until the connection is closed
    string displayName;
    string xuid;
    string identityUUID;

    // Skin/appearance data extracted from the Login packet's client-data
    // JWT (see extractClientSkinData() in LBBNet/Packets/LoginPacket.h/.cpp).
    // Kept as flat primitive fields here (mirroring displayName/xuid/
    // identityUUID above) rather than a LBBNet-layer struct, so this
    // transport-layer header doesn't have to depend on the game-layer one.
    // hasSkinData stays false (and every field below stays at its
    // placeholder default) for connections that sent no usable clientData
    // -- PlayerListPacket.cpp falls back to a baked default skin in that
    // case rather than sending an empty/invalid one.
    bool hasSkinData = false;
    string skinId;
    string skinResourcePatch;       // decoded JSON text
    int32_t skinImageWidth = 0;
    int32_t skinImageHeight = 0;
    vector<uint8_t> skinImageData;  // decoded raw RGBA bytes
    string capeId;
    int32_t capeImageWidth = 0;
    int32_t capeImageHeight = 0;
    vector<uint8_t> capeImageData;  // decoded raw RGBA bytes; empty if no cape
    string skinGeometryData;        // decoded JSON text
    string skinGeometryDataVersion;
    string skinAnimationData;       // decoded JSON text
    string armSize = "wide";        // "wide" or "slim"
    bool personaSkin = false;
    bool premiumSkin = false;
    bool capeOnClassicSkin = false;

    // Whether the client asked to use the blob-cache system (ClientCacheStatus,
    // gamepacket id 0x81 / 129 -- sent right after the resource pack stack,
    // per gophertunnel's conn.go: `conn.expect(IDResourcePackClientResponse,
    // IDClientCacheStatus)`). Not acted on yet since chunk sending isn't
    // implemented, but recorded for when it is.
    bool clientCacheEnabled = false;

    // Set once sendStartGame()'s full spawn sequence has actually gone
    // out for this client, so it only ever happens once. Needed because
    // the spawn sequence can now be triggered from two places: a real
    // ResourcePackClientResponse(Completed) from the client, or — since
    // this server never serves any packs — proactively right after
    // ResourcePacksStack (see completeResourcePackStageAndStartGame() in
    // ResourcePackClientResponsePacket.cpp/.h and its call site in
    // ResourcePackStackPacket.cpp). Without this guard a client that takes
    // both paths (sends Stack, then also sends a Completed response out of
    // habit) would get StartGame/chunks/inventory sent twice.
    bool startGameSent = false;

    // Set once the chunks/inventory/PlayStatus(PlayerSpawn) part of the
    // spawn sequence has gone out, so a client that sends RequestChunkRadius
    // more than once (real clients can re-request a different radius later)
    // doesn't get the whole world+spawn burst repeated. See
    // sendSpawnSequence() in ResourcePackClientResponsePacket.h/.cpp and its
    // call site in PacketHandler.cpp's RequestChunkRadius (0x45) case.
    bool spawnSequenceSent = false;
    // Two-phase spawn: phase 1 (PlayerSpawn + CreativeContent) is sent on
    // RequestChunkRadius; phase 2 (everything else) waits for the client's
    // SetLocalPlayerAsInitialised. See sendSpawnSequencePhase2().
    bool spawnPhase2Sent = false;

    // Legacy RakNet-era login encryption state (see LBBNet/Packets/Encryption.h).
    // NetherNet connections are already encrypted by DTLS, and Minecraft's own
    // AES layer is NOT used over NetherNet, so these stay false/empty. Kept
    // only so Encryption.cpp still compiles.
    bool encryptionEnabled = false;
    vector<uint8_t> encryptionKey; // SHA-256(salt + ECDH secret), 32 bytes
    uint64_t sendPacketCounter = 0; // per-direction, feeds the checksum trailer
    uint64_t recvPacketCounter = 0;
    // Opaque EVP_CIPHER_CTX* (OpenSSL). Stored as void* so this header
    // doesn't need to pull in OpenSSL for every file that just wants
    // ClientState's other fields — see Encryption.cpp for the real type
    // and all the crypto logic that touches these.
    void* sendCipherCtx = nullptr; // outgoing (encrypt)
    void* recvCipherCtx = nullptr; // incoming (decrypt)

    // Live position/rotation, updated from PlayerAuthInput (gamepacket id
    // 144 / 0x90) -- see LBBNet/Packets/PlayerAuthInputPacket.h/.cpp. Real
    // clients send this continuously (many times/sec) once actually in the
    // world, so these fields reflect wherever the player currently is/is
    // looking, not just their StartGame spawn position.
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
    float yaw = 0.0f, pitch = 0.0f, headYaw = 0.0f;
    uint64_t lastAuthInputTick = 0;
    bool receivedAuthInput = false; // true once the first PlayerAuthInput has arrived
    // Tick this client's NetworkChunkPublisherUpdate was last (re-)sent.
    // Real servers don't send this once and leave it -- see the note in
    // streamChunksAround() in Multiplayer.cpp.
    uint64_t lastPublisherUpdateTick = 0;

    // ---- multiplayer / chunk-streaming state (added for 26.51 update) ----
    // This client's synthesized connection handle (see top of file), stored so the server can send to it from
    // code running on behalf of a DIFFERENT client (chat, other players).
    sockaddr_in addr{};
    // Which dimension the player is in (World/Dimension.h). Saved with the player.
    int dimension = kOverworld;
    // Set after a dimension change until the client reports a position near the arrival point; positions
    // it still sends from the old dimension are ignored meanwhile.
    bool dimensionPending = false;
    int dimensionPendingInputs = 0;
    // Where the player stood when leaving the Overworld (feet), to return there.
    bool hasReturn = false;
    float returnX = 0, returnY = 0, returnZ = 0;
    // The id every OTHER client uses for this player (AddPlayer/MovePlayer/
    // RemoveActor). A player's own view of itself is always id 1 (StartGame).
    int64_t entityId = 0;
    // True once the full spawn sequence has gone out (safe to send game
    // packets to this client from other clients' handlers).
    int weatherShown = -1;          // what Weather.cpp last sent (1 rain, 2 thunder); -1: nothing yet
    int weatherDimension = -1;
    bool spawned = false;
    // Chunk the player was last streamed around + chunks the client holds.
    int32_t lastChunkX = 0, lastChunkZ = 0;
    // Set the first time streamChunksAround() runs for this client. Needed
    // because lastChunkX/lastChunkZ default to (0,0), which is a real,
    // reachable chunk -- without this flag, a player who genuinely spawns
    // in chunk (0,0) would skip the very first NetworkChunkPublisherUpdate
    // (see Multiplayer.cpp), since (0,0) would look unchanged.
    bool publisherUpdateSent = false;
    set<pair<int32_t, int32_t>> sentChunks;
    // Blocks this client has broken (creative mode), so a chunk re-sent or
    // streamed in later still shows air there instead of the original
    // generated terrain. Confirmed against Dragonfly's real
    // Player.StartBreaking()/FinishBreaking(): the block position is
    // remembered on StartBreak (no destruction yet), and only actually
    // destroyed once PredictDestroyBlock/StopBreak arrives.
    bool isBreakingBlock = false;
    int32_t breakingX = 0, breakingY = 0, breakingZ = 0;
    set<tuple<int32_t, int32_t, int32_t>> brokenBlocks;

    // ---- pose/action state (PlayerActionPacket.cpp) ----
    // ADDED: internal bookkeeping for StartSneak/StopSneak, StartSprint/
    // StopSprint, and StartSleeping/StopSleeping. Server-side state only --
    // nothing currently broadcasts a pose change to OTHER clients (that
    // would mean sending SetActorData with the sneaking/sprinting metadata
    // flags to everyone else, which is a reasonable next step but a
    // separate piece of work from just tracking the state correctly).
    bool isSneaking = false;
    bool isSprinting = false;
    bool isSleeping = false;
    // PlayerAuthInput extras.
    uint32_t authInputCount = 0;
    uint64_t inputFlagMask = 0;
    uint32_t inputMode = 0, playMode = 0;
    float deltaX = 0.0f, deltaY = 0.0f, deltaZ = 0.0f;
    // Chat flood guard (see Chat.cpp).
    int64_t chatWindowStartMs = 0;
    uint32_t chatWindowCount = 0;

    // ---- inventory state (ItemStackRequestPacket.cpp) ----
    // A single inventory slot's contents. name=="" means empty.
    // stackNetworkId identifies THIS particular stack instance to the
    // client (StackRequestSlotInfo/StackResponseSlotInfo) -- it changes
    // every time the slot's contents change (see nextStackNetworkId
    // below), and is how the client tells "the same stack, unmoved" apart
    // from "a new/different stack now sitting in this slot".
    // aux / blockRuntimeId / nbt carry the rest of the item's identity (potion type, block
    // state, enchantments...) so a stack keeps looking right when the server re-sends it.
    struct ItemStackSlot {
        string name;
        uint16_t count = 0;
        int32_t stackNetworkId = 0;
        uint32_t aux = 0;
        int32_t blockRuntimeId = 0;
        string nbt;   // raw little-endian NBT bytes (empty = none)
    };
    // ContainerHotBar(28), ContainerInventory(29) and
    // ContainerCombinedHotBarAndInventory(12) all address THIS SAME
    // 36-slot array directly by slot number (0-35) -- confirmed against
    // Dragonfly's real server/session/player.go invByID(), which maps all
    // three of those container ids to the one combined inventory object.
    array<ItemStackSlot, 36> mainInventory{};
    ItemStackSlot cursorItem;        // ContainerCursor (59)
    ItemStackSlot offhandItem;       // ContainerOffhand (34)
    array<ItemStackSlot, 4> armorItems{}; // ContainerArmor (6)
    // Holds whatever CraftCreativeStackRequestAction last produced, until
    // the client's own follow-up Take/Place action moves it out --
    // ContainerCreatedOutput (60) always resolves to this ONE slot
    // regardless of the actual slot number the client references, which
    // is a deliberate simplification of Dragonfly's real (larger, general-
    // purpose) crafting-UI inventory: see
    // ItemStackRequestPacket.cpp's handleCraftCreative() comment.
    ItemStackSlot pendingCreatedOutput;
    // Crafting (Crafting.h). craftGrid[0..3] is the 2x2 inventory grid (UI slots 28..31), craftGrid[4..12] the crafting
    // table's 3x3 grid (slots 32..40). craftOutputPending: pendingCreatedOutput holds a crafting result (ingredients are
    // already taken), as opposed to an item picked from the creative menu.
    ItemStackSlot craftGrid[13];
    // Other workstations that use the crafting module (Crafting.h): 0 none, 2 stonecutter, 3 smithing table.
    // stationSlot: stonecutter [0] input; smithing [0] base, [1] addition, [2] template.
    uint8_t craftStation = 0;
    ItemStackSlot stationSlot[3];
    bool craftTableOpen = false;
    bool craftOutputPending = false;
    int32_t craftTableX = 0, craftTableY = 0, craftTableZ = 0;
    // Enchanting table (LBBNet/Server/Workstations.h): the three options the player was last offered, what they were made from,
    // and the seed they come from (it changes after every enchantment, as in vanilla).
    struct EnchantOffer { uint32_t netId = 0; int slot = 0, cost = 0; std::string name; std::vector<std::pair<int, int>> enchants; };
    std::vector<EnchantOffer> enchantOffers;
    std::string enchantSig;
    uint32_t enchantSeed = 0;
    // Monotonically increasing; 0 is reserved for "slot is empty" (matches
    // StackRequestSlotInfo/StackResponseSlotInfo's own convention of
    // treating stackNetworkId<=0 as "none").
    int32_t nextStackNetworkId = 1;
    uint8_t selectedHotbarSlot = 0;   // 0-8, from MobEquipment / PlayerHotbar

    // ---- per-player game state (PlayerData.cpp / Permissions.cpp / Commands.cpp) ----
    // This player's game mode (gm::Survival/Creative/Adventure/Spectator). Set at
    // login from saved player data, else server.properties `gamemode=`.
    int32_t gameMode = 0;
    // Operator status (see Permissions.h). Cached here at login and refreshed by /op, /deop.
    bool isOperator = false;
    // True once saved data was loaded (or a fresh profile created) for this player.
    // Nothing is ever SAVED before this is set, so a player who drops out mid-login
    // cannot overwrite their saved inventory with an empty one.
    bool playerDataLoaded = false;
    // Position/rotation restored from saved data; used by StartGame. posY is the EYE height.
    bool hasSavedPosition = false;
    float savedX = 0, savedY = 0, savedZ = 0, savedYaw = 0, savedPitch = 0;
    // Pose flags last broadcast to other players (sneak/sprint), to send changes only.
    int64_t lastPoseFlags = 0;

    // The furnace / blast furnace / smoker screen this player has open (LBBNet/Server/FurnaceUI.h).
    struct FurnaceWindow {
        bool open = false;
        int dim = 0;
        int32_t x = 0, y = 0, z = 0;
        int outBefore = 0;          // result-slot count when the current request began (pays the stored XP when something was taken)
    } furnaceWin;

    // The brewing stand screen this player has open (LBBNet/Server/BrewingUI.h).
    struct BrewingWindow {
        bool open = false;
        int dim = 0;
        int32_t x = 0, y = 0, z = 0;
    } brewWin;

    struct Ranged {                    // RangedUse.cpp
        bool active = false;           // a draw has been started
        uint64_t startTick = 0;        // ticking::gameTick() when it started
        std::string item;              // what was in hand then
        int slot = 0;
        uint64_t nextThrowTick = 0;    // snowball / egg / xp bottle cooldown
        uint64_t pearlUntilTick = 0;   // ender pearl cooldown (20 ticks)
    } ranged;

    // Experience (LBBNet/Server/Experience.h): whole levels, and the points collected towards the next one.
    int xpLevel = 0, xpPoints = 0;
    int xpSentLevel = -1;
    float xpSentProgress = -1.0f;

    // Health, hunger and the timers behind damage (LBBNet/Server/Survival.h).
    struct Vitals {
        float health = 20.0f, maxHealth = 20.0f;
        int food = 20;
        float saturation = 5.0f, exhaustion = 0.0f;
        bool dead = false;            // died; frozen until the client answers the death screen
        int hurtTicks = 0;            // invulnerability frames left after a hit
        float lastDamage = 0.0f;
        int graceTicks = 0;           // no damage after joining, respawning or changing dimension
        float fallDistance = 0.0f;
        bool havePrev = false;
        float prevX = 0, prevY = 0, prevZ = 0, prevDy = 0;   // last eye position seen
        int airSupply = 300, sentAir = 300;
        int fireTicks = 0;
        int regenTimer = 0;
        bool gliding = false;
        float sentHealth = -1.0f, sentSaturation = -1.0f;   // what the client was last told
        int sentFood = -1;
        bool sentOnFire = false;
    } vit;
    // When the lobby protection last told this player "you can't do that", per action (0 = never).
    // See Protection.h; keeps a held mouse button from flooding the chat.
    int64_t protectionNoticeMs[8] = {};
};

string getClientKey(sockaddr_in clientAddr);

// Returns the state for this client, creating a fresh one on first contact.
ClientState& getOrCreateClient(sockaddr_in clientAddr);

// Assigns/returns the client's numeric index (kept for compatibility with
// packets like ConnectionRequestAccepted that reference a "system index").
uint16_t addClient(sockaddr_in clientAddr);

void removeClient(sockaddr_in clientAddr);
bool isClientConnected(sockaddr_in clientAddr);
ClientState* findExistingClient(sockaddr_in clientAddr);

// Calls fn for every connected client (used for broadcasts).
void forEachClient(const function<void(ClientState&)>& fn);

// Only the players in currentDimension(): for everything that happens at a place in the world.
inline void forEachViewer(const function<void(ClientState&)>& fn) {
    forEachClient([&](ClientState& c) { if (c.dimension == currentDimension()) fn(c); });
}

// Number of currently connected clients. Atomic because the HTTP signaling
// thread reads it (GET /v1/join reports the player count).
extern std::atomic<int> g_clientCount;

// Optional hook invoked from removeClient() just before a client's state is
// destroyed (set by Multiplayer.cpp to announce the departure to others).
extern void (*g_onClientRemoved)(ClientState&);
