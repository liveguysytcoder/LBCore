#pragma once
#include <string>

// NetherNet SDP identity assertions (Mojang's "NetherNet HTTP Signaling -
// Partner Onboarding Guide", section 5).
//
//  * The Minecraft client REQUIRES an `a=identity` attribute in every SDP
//    answer, or it refuses to connect. We produce it here: a self-signed JWT
//    carrying our long-lived public key (`cpk`, a JWK) plus a detached JWS
//    over the answer's `a=fingerprint` lines, signed with the same key.
//  * The client sends its own `a=identity` in the offer. We parse it (for
//    logging), then strip it, because WebRTC libraries reject the unknown
//    attribute.
namespace nethernet {

// Loads the server's P-384 key from `path`, or generates and saves a new one.
// Keep this file: trust is anchored on the KEY, and every player who joined
// over plain HTTP will be asked to re-trust the server if it changes.
bool loadOrCreateServerKey(const std::string& path);

// Returns `answerSdp` with a freshly signed server `a=identity` line inserted
// right before the first `m=` line. Returns "" on failure.
std::string addServerIdentity(const std::string& answerSdp);

// SHA-256 of the server public key, as hex with colons (what a player sees in
// the first-use trust prompt over plain HTTP). Empty if no key is loaded.
std::string serverKeyFingerprint();

struct ClientAssertionInfo {
    bool present = false;
    std::string tokenPayloadPreview;  // first part of the token's JSON claims
    std::string displayName;          // best effort, may be empty
};

// Removes the client's `a=identity` line from `offerSdp` (in place) and
// returns what could be read from it. NOTE: the token signature is NOT
// verified here -- that needs Minecraft's auth-service public keys, which
// this build does not fetch. See README_NETHERNET.md.
ClientAssertionInfo extractAndStripClientIdentity(std::string& offerSdp);

}  // namespace nethernet
