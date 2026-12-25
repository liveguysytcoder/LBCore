#pragma once
// The network side of Access.h: refusing a login, kicking, and the welcome message.
#include <cstdint>
#include <string>
#include "../../LBNet/Platform.h"
#include "../../LBNet/Server/Clients.h"

// Checks a player who is logging in (whitelist, bans, player limit). If refused, tells them why, marks the
// connection as kicked and closes it shortly after; returns false. Call after perm::applyOnLogin().
bool admitPlayer(int sock, sockaddr_in clientAddr, ClientState& state);

// Tells the player why (Disconnect screen), frees their slot at once, saves them and closes the connection
// about a second later so the message arrives. `reason`: 55 kicked, 25 server full.
void kickClient(ClientState& state, const std::string& message, int32_t reason = 55);

void tickKicks();                       // main loop: closes the connections of kicked players when due

// The server-message= text, to this player only. Does nothing if it is empty.
void sendServerMessage(ClientState& state);

// Players that count towards max-players (logged in and not being kicked), not counting `except`.
int playersOnline(const ClientState* except);
