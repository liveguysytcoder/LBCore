#pragma once

// Minimal HTTP/1.1 server implementing Mojang's NetherNet HTTP signaling:
//   GET  /v1/join              -> JSON server info (also the capability probe)
//   POST /v1/join/{networkId}  -> body: SDP offer, response: SDP answer
// Listens on TCP getConfig().port (the number players type in).
//
// Plain HTTP only: players get a one-time "trust this server?" prompt, keyed
// to the identity key (see Identity.h). HTTPS is not implemented here.
namespace nethernet {
bool startSignalingServer();
void stopSignalingServer();
}
