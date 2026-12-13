// Replays 29 request packets captured from a real 1.26.70 client through the decoder.
// Run it with CTest (the CMake build registers it as itemstack_requests):  cmake --build build && ctest --test-dir build --output-on-failure
// Or build it by hand from the project root, in one line:
//   g++ -std=c++17 -w -I. -IConfig -ILogging -ILBNet -ILBBNet/Packets -Itools tools/test_itemstack.cpp LBBNet/Packets/{ItemStackRequestPacket,ItemStackIO,DataTypeHelper,CreativeItems,CreativeItemData,ItemLookup,ItemLookupData}.cpp -o /tmp/test_itemstack && /tmp/test_itemstack
// Expected: "29 of 29 requests decoded, 28 put an item into the inventory" (the 29th is a Drop of an item this fresh test state does not hold).
// Replays request bytes captured from a real 1.26.70 client (lbcore.log.txt) through the decoder.
#include "ItemStackRequestPacket.h"
#include "DataTypeHelper.h"
#include "CreativeItemData.h"
#include "GameMode.h"
#include <iostream>
#include <sstream>
using namespace std;
static int g_sent = 0; static vector<uint8_t> g_last;
void queueGamePacket(ClientState&, const vector<uint8_t>& p) { g_last = p; }
void flushGamePackets(int, sockaddr_in, ClientState&) { g_sent++; }
void broadcastEquipment(ClientState&) {}
int armorSlotForItem(const string&) { return -1; }
void throwDroppedItem(const ClientState&, const ClientState::ItemStackSlot&) {}   // Drop action: world side (ItemEntities.cpp) is not linked into this test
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
        if (!ok || pass <= 3) if (!ok) cout << "vector: " << hx << "\n"; cout << (ok ? "PASS" : "FAIL") << " slot=" << slot << " item=" << (slot >= 0 ? st.mainInventory[slot].name : "-")
             << " x" << (slot >= 0 ? (int)st.mainInventory[slot].count : 0) << " result=" << (g_last.size() > 3 ? (int)g_last[3] : -1) << "\n";
    }
    cout << dec << " of " << (pass + fail) << " requests decoded, " << pass << " put an item into the inventory\n";
    return dec != pass + fail;
}
