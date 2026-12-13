#include "AvailableActorIdentifiersPacket.h"
#include "DataTypeHelper.h"
#include "GamePacketSender.h"
#include <iostream>

using namespace std;

namespace {

// FIXED: this used to write a bare empty TAG_Compound with no keys at all.
// The official 1.26.51 schema (AvailableActorIdentifiersPacketPayload.json)
// explicitly documents this field's runtime constraint as "Verify that the
// tag contains at least the 'idlist' key" -- a compound with no keys fails
// that check. Confirmed against Dragonfly's actual source too
// (server/session/session.go, sendAvailableEntities):
//   nbt.Marshal(map[string]any{"idlist": identifiers})
// where identifiers is a slice of per-entity-type compounds. This project
// has no custom entity types to advertise, so identifiers is an empty
// slice/list -- but the "idlist" key itself still has to be present,
// holding an empty TAG_List, not be absent entirely.
void writeIdentifierListNbt(vector<uint8_t>& buf) {
    writeUByte(buf, 0x0A);          // TAG_Compound (root, unnamed)
    writeVarInt(buf, 0);            // root name length = 0

    writeUByte(buf, 0x09);          // TAG_List
    writeVarInt(buf, 6);            // name length = 6
    buf.insert(buf.end(), {'i','d','l','i','s','t'});
    writeUByte(buf, 0x00);          // list element type = TAG_End (empty-list convention)
    writeVarInt(buf, 0);            // list length = 0

    writeUByte(buf, 0x00);          // TAG_End, closes the root compound
}

} // namespace

void sendAvailableActorIdentifiers(int sock, sockaddr_in clientAddr, ClientState& state) {
    (void)sock; (void)clientAddr;
    // Gamepacket header (varint) for AvailableActorIdentifiers = 119 (0x77).
    vector<uint8_t> packet;
    writeVarInt(packet, 119);

    writeIdentifierListNbt(packet); // Identifier List: {"idlist": []}

    queueGamePacket(state, packet);
    cout << "[Bedrock] Sent AvailableActorIdentifiers (real {\"idlist\": []} structure)\n";
}
