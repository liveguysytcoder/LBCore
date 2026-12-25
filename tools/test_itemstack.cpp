// Replays 29 request packets captured from a real 1.26.70 client through the decoder.
// Run it with CTest (the CMake build registers it as itemstack_requests):  cmake --build build && ctest --test-dir build --output-on-failure
// Or build it by hand from the project root, in one line:
//   g++ -std=c++17 -w -I. -IConfig -ILogging -ILBNet -ILBBNet/Packets -Itools tools/test_itemstack.cpp LBBNet/Packets/{ItemStackRequestPacket,ItemStackIO,DataTypeHelper,CreativeItems,CreativeItemData,ItemLookup,ItemLookupData}.cpp -o /tmp/test_itemstack && /tmp/test_itemstack
// Expected: "29 of 29 requests decoded, 28 put an item into the inventory" (the 29th is a Drop of an item this fresh test state does not hold).
// Replays request bytes captured from a real 1.26.70 client (lbcore.log.txt) through the decoder.
#include "../LBBNet/Server/FurnaceUI.h"
#include "../LBBNet/Server/BrewingUI.h"
#include "ItemStackRequestPacket.h"
#include "DataTypeHelper.h"
#include "CreativeItemData.h"
#include "GameMode.h"
#include "../LBBNet/Server/Crafting.h"
#include "../LBBNet/Server/Workstations.h"
#include "../LBBNet/Server/MapNet.h"
#include <iostream>
#include <sstream>
using namespace std;
static int g_sent = 0; static vector<uint8_t> g_last;
void queueGamePacket(ClientState&, const vector<uint8_t>& p) { g_last = p; }
void flushGamePackets(int, sockaddr_in, ClientState&) { g_sent++; }
void broadcastEquipment(ClientState&) {}
int armorSlotForItem(const string&) { return -1; }
void throwDroppedItem(const ClientState&, const ClientState::ItemStackSlot&) {}   // Drop action: world side (ItemEntities.cpp) is not linked into this test
// Crafting is tested in test_crafting; this decoder test only needs the calls to link.
void resyncInventory(ClientState&) {}
// Furnace screens are not part of this test (tools/test_furnace.cpp covers them).
namespace furnace {
bool isFurnaceContainer(uint8_t) { return false; }
Slot* slotFor(ClientState&, uint8_t, int*) { return nullptr; }
bool placeAllowed(uint8_t, const Slot&) { return true; }
void afterPlayerChange(ClientState&) {}
void beforeRequest(ClientState&) {}
bool stillUsable(ClientState&) { return true; }
}
// Brewing screens are not part of this test either (tools/test_brewing.cpp).
namespace brewing {
bool isBrewingContainer(uint8_t) { return false; }
int indexFor(uint8_t, uint8_t) { return -1; }
Slot* slotFor(ClientState&, uint8_t, uint8_t) { return nullptr; }
State* openState(ClientState&) { return nullptr; }
bool mayPlace(int, const Slot&) { return false; }
int maxCount(int) { return 64; }
bool stillUsable(ClientState&) { return true; }
void afterPlayerChange(ClientState&) {}
}
// Workstations are covered by tools/test_workstations.cpp.
namespace workstation {
Outcome enchantPick(ClientState&, uint32_t) { return Outcome(); }
Outcome anvilCraft(ClientState&, const string&) { return Outcome(); }
Outcome grindstoneCraft(ClientState&) { return Outcome(); }
Outcome loomCraft(ClientState&, const string&, int) { return Outcome(); }
Outcome cartographyCraft(ClientState&) { return Outcome(); }
void afterRequest(int, sockaddr_in, ClientState&) {}
}
// Maps are covered by tools/test_cartography.cpp.
namespace maps {
MapInfo* add(const MapSpec&) { return nullptr; }
void lock(int64_t) {}
int64_t idOf(const ClientState::ItemStackSlot&) { return 0; }
void sendMap(ClientState&, int64_t) {}
}
namespace crafting {
bool tableStillUsable(ClientState&) { return true; }
CraftResult craftFromGrid(ClientState&, uint32_t, int) { return CraftResult(); }
CraftResult craftAuto(ClientState&, uint32_t, int) { return CraftResult(); }
int gridIndexForSlot(const ClientState&, int) { return -1; }
int slotForGridIndex(int i) { return i; }
CraftResult craftAtStation(ClientState&, uint32_t, int) { return CraftResult(); }
int stationIndexFor(const ClientState&, int, int) { return -1; }
bool containerIsInventory(int) { return false; }
}
#include "test_itemstack_vectors.inc"
int main() {
    int pass = 0, fail = 0, dec = 0;
    for (const char* hx : kVectors) {
        vector<uint8_t> pkt = {0x93, 0x01};   // packet id 147 as varuint
        istringstream is(hx); string t; while (is >> t) pkt.push_back((uint8_t)stoi(t, nullptr, 16));
        ClientState st; st.gameMode = gm::Creative; g_sent = 0; g_last.clear();
        handleItemStackRequest(-1, sockaddr_in{}, st, pkt, 2);
        // the hex dump the log printed started right after the packet id; slot 2 or whichever the request targets
        int slot = -1; for (size_t i = 0; i < st.mainInventory.size(); i++) if (st.mainInventory[i].count) slot = (int)i;
        bool decoded = g_sent == 1;               // a response was produced => the packet parsed to the end
        bool ok = decoded && slot >= 0 && g_last.size() > 3 && g_last[3] == 0;
        if (decoded) dec++;
        if (ok) pass++; else fail++;
        if (!ok) cout << "vector: " << hx << "\n";
        cout << (ok ? "PASS" : "FAIL") << " slot=" << slot << " item=" << (slot >= 0 ? st.mainInventory[slot].name : "-")
             << " x" << (slot >= 0 ? (int)st.mainInventory[slot].count : 0) << " result=" << (g_last.size() > 3 ? (int)g_last[3] : -1) << "\n";
    }
    cout << dec << " of " << (pass + fail) << " requests decoded, " << pass << " put an item into the inventory\n";
    return dec != pass + fail;
}
