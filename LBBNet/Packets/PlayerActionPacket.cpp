#include "../Server/Experience.h"
#include "../World/ItemEntities.h"
#include "PlayerActionPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include "BlockHash.h"
#include "UpdateBlockBroadcast.h"
#include "ReachCheck.h"
#include "GameMode.h"
#include "../World/WorldEdits.h"
#include "../World/Gravity.h"
#include "../World/Openables.h"
#include "BlockDrops.h"
#include "BlockPlacement.h"
#include "BlockBreakEffects.h"
#include "BlockSounds.h"
#include "Multiplayer.h"
#include "PlayerInventory.h"
#include "../Server/Protection.h"
#include "../Server/Survival.h"
#include "../Server/ToolRules.h"
#include "../Server/ToolUse.h"
#include "RespawnPacket.h"
#include <climits>
#include <iostream>

using namespace std;

namespace {
// PlayerAction's ActionType values, confirmed against gophertunnel's real
// minecraft/protocol/player.go const block (counted by iota, including
// every unnamed step in between -- there are no gaps in this particular
// enum, unlike some others).
constexpr int32_t kActionStartBreak = 0;
constexpr int32_t kActionAbortBreak = 1;
constexpr int32_t kActionStopBreak = 2;
constexpr int32_t kActionStartSleeping = 5;
constexpr int32_t kActionStopSleeping = 6;
constexpr int32_t kActionRespawn = 7;
constexpr int32_t kActionJump = 8;
constexpr int32_t kActionStartGlide = 15;
constexpr int32_t kActionStopGlide = 16;
constexpr int32_t kActionStartSprint = 9;
constexpr int32_t kActionStopSprint = 10;
constexpr int32_t kActionStartSneak = 11;
constexpr int32_t kActionStopSneak = 12;
constexpr int32_t kActionCreativeDestroy = 13;
constexpr int32_t kActionPredictDestroyBlock = 26;
constexpr int32_t kActionContinueDestroyBlock = 27;

// Sends the real block back to just THIS client, undoing whatever it
// already (wrongly) predicted locally. See ReachCheck.h and
// UpdateBlockBroadcast.h's sendUpdateBlockTo() comment for why this is
// needed at all -- a Bedrock client applies a break/place to its own view
// the instant it acts, before the server has said anything.
void correctClientBlock(ClientState& state, int32_t x, int32_t y, int32_t z) {
    sendUpdateBlockTo(state, x, y, z, trueBlockHashAt(x, y, z));
}

// The actual destruction. CONFIRMED against Dragonfly's real
// Player.BreakBlock(): sets the block to air and (for creative mode, which
// is the only mode this project has) drops nothing.
//
// UPDATED: this used to send UpdateBlock back to only the ONE client who
// broke the block, and never recorded the change anywhere else -- so
// another player, or this same player re-entering render distance, would
// still see the original block once the chunk was (re)sent. Both are fixed
// now: recordBlockEdit() makes LevelChunkPacket.cpp regenerate the chunk
// with the break baked in from then on (see WorldEdits.h), and
// broadcastUpdateBlock() tells every currently spawned client immediately,
// not just this one.
//
// Particles/sound: Dragonfly sends them as a separate particle call, and Mojang's block-breaking doc is explicit that
// the client does NOT predict them -- the server must broadcast LevelEvents (see BlockBreakEffects.h). So a break
// sends UpdateBlock AND a ParticlesDestroyBlock LevelEvent (an earlier version dropped the latter by mistake).
void breakBlockAt(ClientState& breaker, int32_t x, int32_t y, int32_t z) {
    const string name = trueBlockAt(x, y, z);
    if (name == "minecraft:air") return;                   // already gone (client sends several notifications)
    const int32_t hash = trueBlockHashAt(x, y, z);         // read BEFORE the edit: the drop depends on the variant
    // A door or a two-block-tall plant is one thing: breaking either half takes the other with it (and drops once).
    const int half = doublePlantHalf(x, y, z);
    int32_t partnerY = half == 1 ? y + 1 : half == 2 ? y - 1 : INT32_MIN;
    int32_t doorY;
    if (openables::otherHalf(x, y, z, doorY)) partnerY = doorY;

    survival::onBlockBreak(breaker);
    recordBlockEdit(x, y, z, "minecraft:air");
    int32_t airHash = computeBlockHash("minecraft:air", {});
    broadcastUpdateBlock(x, y, z, airHash);
    if (partnerY != INT32_MIN) {
        recordBlockEdit(x, partnerY, z, "minecraft:air");
        broadcastUpdateBlock(x, partnerY, z, airHash);
    }
    // The client does not predict break particles/sound -- the server must send them. LevelEvent 2001 covers both.
    blockBreakStopEffects(x, y, z);
    blockBreakDestroyEffects(x, y, z, hash);
    // No PlaySound here: LevelEvent 2001 above already plays the break sound on the client.
    cout << "[Bedrock] " << breaker.displayName << " broke " << name << " at (" << x << ", " << y << ", " << z << ")\n";
    gravityCheckAround(x, y, z);         // whatever was resting on this block (a sand tower, ...) now falls

    // Survival: the drops appear as item entities on the ground. Creative players get no drops.
    if (!gm::isCreative(breaker.gameMode)) {
        const ClientState::ItemStackSlot held = breaker.mainInventory[breaker.selectedHotbarSlot < 9 ? breaker.selectedHotbarSlot : 0];
        vector<BlockDrop> drops;
        blockDrops(name, hash, drops, &held);
        for (const BlockDrop& d : drops) {
            ResolvedItem item;
            if (!resolveItemName(d.item, 0, item)) continue;
            ClientState::ItemStackSlot stack;
            stack.name = item.name; stack.aux = item.aux; stack.blockRuntimeId = item.blockRuntimeId;
            stack.nbt = item.nbt; stack.count = (uint16_t)d.count;
            spawnBlockDrop(stack, x, y, z);
        }
        // Ores, spawners and sculk also give XP orbs -- but only where the break really gave something (an ore that needs a
        // better tool gives neither items nor XP), spawners excepted: they drop nothing and always give XP.
        if (!drops.empty() || name == "minecraft:mob_spawner" || name == "minecraft:monster_spawner")
            experience::onBlockBroken(name, breaker.dimension, x, y, z);
        if (held.count) tooluse::wearHeld(breaker, toolrules::breakWear(held.name, toolrules::blockInfo(name).hardness));
    }
}

// Blocks nobody may break in survival/adventure-style play (creative can still remove them).
bool unbreakableInSurvival(const string& n) {
    static const char* k[] = {"minecraft:bedrock", "minecraft:barrier", "minecraft:command_block",
        "minecraft:chain_command_block", "minecraft:repeating_command_block", "minecraft:structure_block",
        "minecraft:jigsaw", "minecraft:end_portal_frame", "minecraft:end_portal", "minecraft:portal",
        "minecraft:reinforced_deepslate", "minecraft:allow", "minecraft:deny", "minecraft:border_block"};
    for (const char* e : k) if (n == e) return true;
    return false;
}
} // namespace

void applyBlockAction(ClientState& state, int32_t actionType, int32_t bx, int32_t by, int32_t bz, int32_t face);

void handlePlayerAction(int sock, sockaddr_in clientAddr, ClientState& state,
                         const vector<uint8_t>& data, size_t offset) {
        /* uint64_t entityRuntimeId = */ readVarInt64(data, offset); // ActorRuntimeID (varuint64)
    int32_t actionType = readZigZag32(data, offset);
    int32_t bx = readZigZag32(data, offset), by = readZigZag32(data, offset), bz = readZigZag32(data, offset); // BlockPosition
    /* result position, unused here */ readZigZag32(data, offset); readZigZag32(data, offset); readZigZag32(data, offset);
    int32_t face = readZigZag32(data, offset);

    switch (actionType) {
        case kActionStartBreak: case kActionAbortBreak: case kActionStopBreak:
        case kActionPredictDestroyBlock: case kActionCreativeDestroy: case kActionContinueDestroyBlock:
            applyBlockAction(state, actionType, bx, by, bz, face);
            break;
        case kActionStartSleeping:
            // Matches Dragonfly's case for StartSleeping: a genuine no-op
            // there too (dragonfly's own switch does nothing for it --
            // bed-entry is driven by the world's bed block itself when the
            // player interacts with it, not by this action). This project
            // has no bed block at all yet, so there is nothing to validate
            // (no "is the bed safe/empty/close enough" check is possible
            // without a bed to check against) -- tracked as a scope gap,
            // not silently dropped.
            break;
        case kActionStopSleeping:
            // Matches Dragonfly's c.Wake().
            state.isSleeping = false;
            break;
        case kActionRespawn:
            // The client pressed "Respawn": answer with the Respawn packets that tell it where it comes
            // back (level.dat's spawn or the nearest safe spot). See RespawnPacket.h.
            handleRespawnRequest(sock, clientAddr, state);
            break;
        case kActionStartGlide: survival::setGliding(state, true); break;
        case kActionStopGlide: survival::setGliding(state, false); break;
        case kActionJump:
            // Matches Dragonfly's own switch: not handled there either
            // (no case for it at all -- falls through to its `default`,
            // which errors in Dragonfly only because IT treats any
            // completely unlisted action as a protocol error; the action
            // itself carries no state to update). Purely a client-local
            // animation trigger. Survival: jumping costs hunger.
            survival::onJump(state);
            break;
        case kActionStartSprint:
            state.isSprinting = true;
            broadcastPoseIfChanged(state);
            break;
        case kActionStopSprint:
            state.isSprinting = false;
            broadcastPoseIfChanged(state);
            break;
        case kActionStartSneak:
            state.isSneaking = true;
            broadcastPoseIfChanged(state);
            break;
        case kActionStopSneak:
            state.isSneaking = false;
            broadcastPoseIfChanged(state);
            break;

        default:
            // Every other action (glide/swim/spin-attack/item-use/etc.) --
            // this project doesn't track player state for these yet, so
            // they're silently ignored for now rather than treated as an
            // error.
            break;
    }
}

// Block-breaking actions. They arrive either as standalone PlayerAction packets or (with "Server Authoritative
// Block Breaking" on, which StartGame enables) as PlayerBlockActions embedded in PlayerAuthInput.
void applyBlockAction(ClientState& state, int32_t actionType, int32_t bx, int32_t by, int32_t bz, int32_t face) {
    if (state.vit.dead) return;             // on the death screen
    switch (actionType) {
        case kActionStartBreak:
            // Lobby protection: only operators change the world (see Protection.h).
            if (!protect::guard(state, protect::Action::BreakBlock, trueBlockAt(bx, by, bz))) {
                correctClientBlock(state, bx, by, bz);     // the client may already have removed it locally
                state.isBreakingBlock = false;
                break;
            }
            // Game mode: adventure and spectator players cannot break blocks,
            // and (outside creative) neither can anyone break bedrock.
            if (!gm::canBuild(state.gameMode) ||
                (!gm::isCreative(state.gameMode) && unbreakableInSurvival(trueBlockAt(bx, by, bz)))) {
                cout << "[Bedrock] Rejected StartBreak at (" << bx << ", " << by << ", " << bz
                     << ") -- not allowed in " << gm::name(state.gameMode) << " mode (or unbreakable block)\n";
                correctClientBlock(state, bx, by, bz);
                state.isBreakingBlock = false;
                break;
            }
            // ADDED: reach check. Matches Dragonfly's StartBreaking() in
            // every other respect -- remember the position, don't destroy
            // anything yet -- but a real server never even lets the
            // breaking START if the target is out of reach. Rejecting here
            // means a StopBreak/PredictDestroyBlock that follows later
            // finds isBreakingBlock still false and does nothing (see
            // below), so this one check covers the whole sequence.
            if (!withinReach(state, bx, by, bz)) {
                cout << "[Bedrock] Rejected StartBreak at (" << bx << ", " << by << ", " << bz
                     << ") -- out of reach\n";
                correctClientBlock(state, bx, by, bz);
                state.isBreakingBlock = false;
                break;
            }
            state.isBreakingBlock = true;
            state.breakingX = bx; state.breakingY = by; state.breakingZ = bz;
            if (gm::isCreative(state.gameMode)) { breakBlockAt(state, bx, by, bz); state.isBreakingBlock = false; } // creative breaks instantly
            else { blockBreakStartEffects(state, bx, by, bz); blockBreakContinueEffects(state, bx, by, bz, face); }
            break;
        case kActionContinueDestroyBlock:
            // Still mining: keep the chips flying and the crack rate current (client does not predict these).
            if (!protect::allowed(state, protect::Action::BreakBlock)) break;   // refused already at StartBreak; no per-tick work
            if (gm::isCreative(state.gameMode)) break;
            if (state.isBreakingBlock && bx == state.breakingX && by == state.breakingY && bz == state.breakingZ) {
                blockBreakContinueEffects(state, bx, by, bz, face);
                break;
            }
            // The player is still holding the button but now aims at a DIFFERENT block (or carried on after the previous
            // one broke): the client sends only ContinueDestroyBlock for the new block, no StartDestroyBlock. Retarget:
            // remove the crack from the old block and start a fresh one on the new block (mining progress restarts).
            if (trueBlockAt(bx, by, bz) == "minecraft:air") break;       // stray continue on an already-broken block
            if (state.isBreakingBlock) blockBreakStopEffects(state.breakingX, state.breakingY, state.breakingZ);
            state.isBreakingBlock = false;
            applyBlockAction(state, kActionStartBreak, bx, by, bz, face);
            break;
        case kActionAbortBreak:
            // Matches Dragonfly's AbortBreaking(): cancel, no destruction,
            // no correction needed -- the client is the one cancelling.
            if (state.isBreakingBlock) blockBreakStopEffects(state.breakingX, state.breakingY, state.breakingZ);
            state.isBreakingBlock = false;
            break;
        case kActionStopBreak:
        case kActionPredictDestroyBlock:
            // Matches Dragonfly's FinishBreaking() -> BreakBlock(): this is
            // the real destruction point, using the remembered position
            // (not necessarily the position on this specific packet, same
            // as the real handler does with s.breakingPos).
            //
            // ADDED: re-check reach here too, using the player's CURRENT
            // position -- not just at StartBreak. A player who started a
            // legal break and then ran out of range before it finished
            // should not have it go through either.
            // Lobby protection again: a client that skipped StartBreak, or was demoted mid-break, must not get
            // through here. Put back both the block it names and the one being broken.
            if (!protect::guard(state, protect::Action::BreakBlock, trueBlockAt(bx, by, bz))) {
                correctClientBlock(state, bx, by, bz);
                if (state.isBreakingBlock) {
                    blockBreakStopEffects(state.breakingX, state.breakingY, state.breakingZ);
                    correctClientBlock(state, state.breakingX, state.breakingY, state.breakingZ);
                }
                state.isBreakingBlock = false;
                break;
            }
            if (actionType == kActionPredictDestroyBlock && state.isBreakingBlock && !gm::isCreative(state.gameMode) &&
                (bx != state.breakingX || by != state.breakingY || bz != state.breakingZ)) {
                // The client already removed a block the server is not breaking (it predicts locally): put it back.
                correctClientBlock(state, bx, by, bz);
            }
            if (state.isBreakingBlock && !gm::canBuild(state.gameMode)) {
                // Game mode changed or a modified client skipped StartBreak:
                // never destroy anything for adventure/spectator.
                correctClientBlock(state, state.breakingX, state.breakingY, state.breakingZ);
            } else if (state.isBreakingBlock) {
                if (!gm::isCreative(state.gameMode) && unbreakableInSurvival(trueBlockAt(state.breakingX, state.breakingY, state.breakingZ))) {
                    correctClientBlock(state, state.breakingX, state.breakingY, state.breakingZ);
                } else if (withinReach(state, state.breakingX, state.breakingY, state.breakingZ)) {
                    breakBlockAt(state, state.breakingX, state.breakingY, state.breakingZ);
                } else {
                    cout << "[Bedrock] Rejected break completion at (" << state.breakingX << ", "
                         << state.breakingY << ", " << state.breakingZ << ") -- out of reach\n";
                    correctClientBlock(state, state.breakingX, state.breakingY, state.breakingZ);
                }
            }
            state.isBreakingBlock = false;
            break;
        case kActionCreativeDestroy:
            if (!protect::guard(state, protect::Action::BreakBlock, trueBlockAt(bx, by, bz))) {
                correctClientBlock(state, bx, by, bz);
                break;
            }
            if (gm::isCreative(state.gameMode) && withinReach(state, bx, by, bz)) breakBlockAt(state, bx, by, bz);
            break;

        default: break;
    }
}
