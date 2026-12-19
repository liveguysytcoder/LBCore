#pragma once
#include <cstdint>
#include <string>

using namespace std;

// Block place / break sounds, sent as PlaySound (packet 86) with a Bedrock sound_definitions name ("dig.wood", ...).
// The server-authoritative client plays NO block sounds on its own (it does not predict them), and the LevelSoundEvent
// route produced no audible sound on a real 2259 client, so the named-sound route is used instead.
void playBlockPlaceSound(int32_t x, int32_t y, int32_t z, const string& blockName);
void playBlockBreakSound(int32_t x, int32_t y, int32_t z, const string& blockName);

// Plays `name` to every spawned player, as coming from (x, y, z) (bucket and lava-meets-water sounds).
void playSoundAt(const string& name, float x, float y, float z, float volume, float pitch);

// Plays `name` to every spawned player at their own position (console command `sound <name> [volume] [pitch]`, for testing).
void playNamedSoundToAll(const string& name, float volume, float pitch);

// Called when a client reports a PacketViolationWarning for packet 86: stops sending named sounds until restart.
void handleNamedSoundViolation();
