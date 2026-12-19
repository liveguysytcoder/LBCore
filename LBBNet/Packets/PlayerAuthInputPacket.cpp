#include "../Server/Survival.h"
#include "DimensionChange.h"
#include "PlayerAuthInputPacket.h"
#include "DataTypeHelper.h"
#include "Multiplayer.h"
#include "ResourcePackClientResponsePacket.h"
#include "ItemUse.h"
#include "ItemStackRequestPacket.h"
#include "PlayerActionPacket.h"
#include <bitset>
#include <cstdio>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace std;

void handlePlayerAuthInput(int sock, sockaddr_in clientAddr, ClientState& state,
                           const vector<uint8_t>& data, size_t& offset) {
    // ---- front block (unchanged from the earlier, real-client-verified parse) ----
    float pitch = readFloat(data, offset);
    float yaw   = readFloat(data, offset);
    float posX  = readFloat(data, offset);
    float posY  = readFloat(data, offset);
    float posZ  = readFloat(data, offset);
    (void)readFloat(data, offset);         // move_vector.x
    (void)readFloat(data, offset);         // move_vector.z
    float headYaw = readFloat(data, offset);

    // Fallback release for the second spawn phase: a client that is already
    // sending input but never sent SetLocalPlayerAsInitialised must not be left
    // waiting forever. The log line says which trigger fired, which shows whether
    // the client survived phase 1 on its own.
    if (state.spawnSequenceSent && !state.spawnPhase2Sent)
        sendSpawnSequencePhase2(sock, clientAddr, state,
            "first PlayerAuthInput (client did NOT send SetLocalPlayerAsInitialised)");

    if (state.vit.dead) return;             // on the death screen: nothing the client does counts until it respawns

    // After a dimension change, positions still coming from the old place are ignored.
    if (state.dimensionPending) {
        const float dx = posX - state.posX, dz = posZ - state.posZ;
        const float dy = posY - state.posY;
        if ((dx * dx + dz * dz > 16.0f * 16.0f || fabsf(dy) > 32.0f) && ++state.dimensionPendingInputs < 200) return;
        state.dimensionPending = false;
    }

    bool moved = !state.receivedAuthInput
              || fabsf(posX - state.posX) > 0.001f || fabsf(posY - state.posY) > 0.001f
              || fabsf(posZ - state.posZ) > 0.001f || fabsf(yaw - state.yaw) > 0.01f
              || fabsf(pitch - state.pitch) > 0.01f || fabsf(headYaw - state.headYaw) > 0.01f;

    state.pitch = pitch;
    state.yaw = yaw;
    state.posX = posX;
    state.posY = posY;
    state.posZ = posZ;
    state.headYaw = headYaw;
    state.receivedAuthInput = true;
    survival::onMove(state);                // falling, sprint exhaustion
    if (rescueFromVoid(sock, clientAddr, state)) return;

    // ---- extended fields (best effort; a misparse here must never lose the
    // position update above, so failures are swallowed) ----
    try {
        uint32_t flagCount = readVarInt(data, offset);
        if (flagCount <= 80) {                        // sanity: real clients send far fewer
            std::bitset<128> flags;
            for (uint32_t i = 0; i < flagCount; i++) {
                int32_t id = readZigZag32(data, offset);
                if (id >= 0 && id < 128) flags.set(id);
            }
            uint64_t mask = 0;
            for (int i = 0; i < 64; i++) if (flags.test(i)) mask |= (1ULL << i);
            state.inputFlagMask = mask;
            // Sneak / sprint transitions (InputData: 25 StartSprinting, 26 StopSprinting,
            // 27 StartSneaking, 28 StopSneaking). With server-authoritative input these
            // replace the old PlayerAction sneak/sprint packets.
            if (flags.test(27)) state.isSneaking = true;
            if (flags.test(28)) state.isSneaking = false;
            if (flags.test(25)) state.isSprinting = true;
            if (flags.test(26)) state.isSprinting = false;
            state.inputMode = readVarInt(data, offset);
            state.playMode = readVarInt(data, offset);
            (void)readZigZag32(data, offset);         // interaction model
            (void)readFloat(data, offset);            // interact pitch
            (void)readFloat(data, offset);            // interact yaw
            state.lastAuthInputTick = readVarInt64(data, offset);
            state.deltaX = readFloat(data, offset);
            state.deltaY = readFloat(data, offset);
            state.deltaZ = readFloat(data, offset);

            // ---- optional sections, in wire order, each present only when its input flag is set ----
            // 34 PerformItemInteraction: block placing / right-click happen HERE, not in a separate packet.
            if (flags.test(34)) {
                ItemUseTx tx;
                if (!readItemUseTransaction(data, offset, /*standalone=*/false, tx)) {
                    cout << "[Bedrock] PlayerAuthInput: could not decode item-use transaction, skipping rest of tail\n";
                    throw out_of_range("item use");
                }
                handleItemUse(sock, clientAddr, state, tx);
            }
            // 36 PerformItemStackRequest: HUD predictions (mining durability) as a normal ItemStackRequest.
            if (flags.test(36)) processItemStackRequest(sock, clientAddr, state, data, offset);
            // 35 PerformBlockActions: PlayerBlockActions (start/stop/predict destroy ...). Server-authoritative
            // block breaking is enabled in StartGame, so this is where breaking really arrives.
            if (flags.test(35)) {
                // Layout seen on the wire (real client, dumped from the log): after Pos Delta come three extra bytes
                // (00 00 01 -- one presence byte each for Item Use Transaction / Item Stack Request / Block Actions),
                // THEN the action count (varuint32), then the actions, then two bytes (vehicle presence 00 00) and a
                // fixed 28-byte tail (analog move Vec2 + camera Vec3 + raw move Vec2). Reading the count at +0 gave 0.
                // So find the start of the array by trying a few skips and keeping the one that ends exactly where
                // that fixed tail begins; fall back to the first skip that parses to plausible actions.
                struct BlockAct { int32_t type, x, y, z, face; };
                auto hasPos = [](int32_t t) { return t == 0 || t == 1 || t == 2 || t == 18 || t == 26 || t == 27; };
                auto parseAt = [&](size_t p, vector<BlockAct>& out, size_t& end) -> bool {
                    try {
                        uint32_t n = readVarInt(data, p);
                        if (n == 0 || n > 64) return false;
                        out.clear();
                        for (uint32_t i = 0; i < n; i++) {
                            BlockAct a{};
                            a.type = readZigZag32(data, p);
                            if (a.type < 0 || a.type > 40) return false;
                            if (hasPos(a.type)) {
                                a.x = readZigZag32(data, p); a.y = readZigZag32(data, p); a.z = readZigZag32(data, p);
                                a.face = readZigZag32(data, p);
                                if (a.face < 0 || a.face > 5) return false;
                            }
                            out.push_back(a);
                        }
                        end = p;
                        return true;
                    } catch (const exception&) { return false; }
                };
                const size_t expectEnd = data.size() >= 30 ? data.size() - 30 : (size_t)-1;
                vector<BlockAct> acts, best;
                size_t end = 0;
                bool found = false, exact = false;
                for (size_t skip = 0; skip <= 3 && !exact; skip++) {
                    if (!parseAt(offset + skip, acts, end)) continue;
                    if (end == expectEnd) { best = acts; found = true; exact = true; }
                    else if (!found) { best = acts; found = true; }
                }
                for (const BlockAct& a : best) {
                    cout << "[BlockDebug] block action type=" << a.type << " pos=(" << a.x << ", " << a.y << ", " << a.z << ") face=" << a.face << "\n";
                    applyBlockAction(state, a.type, a.x, a.y, a.z, a.face);
                }
                if (!found) cout << "[BlockDebug] PerformBlockActions set but no action list could be decoded\n";
            }
        }
    } catch (const exception& e) {
        cout << "[BlockDebug] PlayerAuthInput tail parse stopped: " << e.what() << " (flags mask=" << state.inputFlagMask << ")\n";
        // shorter than expected / undecodable: keep whatever was parsed (position was already applied above)
    }

    // Log the first input and then only every 100th, instead of ~20 lines/sec.
    if (state.authInputCount++ % 100 == 0) {
        cout << "[Bedrock] PlayerAuthInput: pos=(" << posX << ", " << posY << ", " << posZ
             << ") yaw=" << yaw << " pitch=" << pitch << " tick=" << state.lastAuthInputTick
             << " flags=" << state.inputFlagMask << "\n";
    }

    streamChunksAround(sock, clientAddr, state);
    broadcastPoseIfChanged(state);
    if (moved || state.authInputCount % 20 == 0) broadcastMovement(state);
}
