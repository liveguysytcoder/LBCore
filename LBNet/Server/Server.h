#pragma once
#include <iostream>
#include "../Platform.h"
#include <cstring>
#include <vector>

using namespace std;

// Runs the server until stopServer() is called. Starts the NetherNet transport
// (HTTP signaling + WebRTC) and then processes its events on THIS thread --
// every piece of game logic runs here, so no game-state locking is needed.
void start();
void stopServer();

extern bool running;

// Vestigial "socket" argument. The game layer's senders were written as
// f(int sock, sockaddr_in client, ClientState&). NetherNet has no server
// socket, so this is just a "transport is up" flag: >= 0 while the server is
// running, -1 otherwise. (DisconnectPacket.cpp checks it.) The value is not
// used for any I/O.
extern int serverSocket;
