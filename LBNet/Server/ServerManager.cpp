#include "ServerManager.h"
#include "../../Config/Config.h"
#include <iostream>

using namespace std;

int LBStart() {
    cout << "[ServerManager] Starting server...\n";

    start();  // This must be defined in another .cpp file (like Server.cpp)

    cout << "[ServerManager] Server stopped.\n";
    return 0;
}