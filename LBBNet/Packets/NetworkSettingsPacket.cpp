#include "NetworkSettingsPacket.h"
#include "../../LBNet/NetherNet/NetherNetServer.h"
#include "DataTypeHelper.h"
#include <iostream>
#include <vector>
#include "../../LBNet/Platform.h"
using namespace std;

void sendNetworkSettings(int sock, sockaddr_in clientAddr, ClientState& state) {
    // Layer 1: NetworkSettings packet content.
    // Gamepacket header (10-bit id + 2-bit sender subclient + 2-bit target
    // subclient, packed into a varint). We don't support split-screen
    // subclients, so both subclient fields are 0 and the header is just the
    // packet id itself.
    vector<uint8_t> packet;
    writeVarInt(packet, 0x8F);
    // Switched from CompressionAlgorithm=none to real Zlib compression.
    // "None" is valid per the wiki, but a bedrock-protocol (npm) test
    // client crashed trying to build its own Login reply against it --
    // tried to apply algorithm 0xFFFF as if it were a real codec, got
    // nothing back, and hit a Buffer.concat error on an undefined
    // compressed buffer. Raising the threshold alone didn't help, since
    // the client's crash was about the algorithm id itself, not the
    // threshold. Zlib is what real production Bedrock servers use (see
    // the wiki's own compression section and Compression.h/.cpp's
    // existing zlib helpers, previously unused), and every client
    // implementation is expected to support it, so this sidesteps the
    // "none" edge case entirely instead of relying on every client
    // handling it correctly.
    writeUShort(packet, 1);       // CompressionThreshold — real BDS default, compress anything above 1 byte
    writeUShort(packet, 0x0000);  // CompressionAlgorithm = Zlib
    writeBool(packet, false);
    writeUByte(packet, 0);
    writeFloat(packet, 0.0f);
    // NEW in protocol 2259 (1.26.70): "SCTP Recovery Profile" (uint8 enum: 0 Default, 1 Fast, 2 Balanced)
    // appended to NetworkSettings. Without this byte the 2259 client cannot read the packet, reports
    // "BinaryStream read() overflow" in a PacketViolationWarning and drops the connection.
    writeUByte(packet, 0);        // SCTP Recovery Profile = Default

    // Layer 2: batch wrapper. This reply goes out BEFORE compression is
    // active, so it is just varint(length) + packet -- no algorithm-id byte.
    // Over NetherNet there is also no 0xFE marker in front (that byte was a
    // RakNet-era convention).
    vector<uint8_t> payload;
    writeVarInt(payload, (uint32_t)packet.size());
    payload.insert(payload.end(), packet.begin(), packet.end());

    printNetworkSettingsLayers(packet, payload);

    (void)sock;
    if (!nethernet::nethernetSend(nethernet::addrToConnId(clientAddr), payload)) {
        cout << "[NetworkSettings] send failed - connection is gone\n";
        return;
    }
    cout << "Sent NetworkSettings(" << payload.size() << " bytes)\n";

    // Bedrock's compression negotiation is server-decided and takes effect
    // immediately for every batch after this one -- there's no ack from the
    // client to wait for. Both directions (PacketHandler.cpp's incoming
    // decompress, GamePacketSender.cpp's outgoing compress) key off this
    // flag, so it must flip the moment NetworkSettings actually goes out.
    state.compressionEnabled = true;
}

void printNetworkSettingsLayers(const vector<uint8_t>& packet, const vector<uint8_t>& payload) {
    // Layer 1
    cout << "===========================================\n";
    cout << "NetworkSettings Packet (Layer 1)\n";
    cout << "===========================================\n";
    // The game packet header (0x8F) is written with writeVarInt, and 0x8F
    // (143) is >= 0x80, so it actually takes 2 bytes on the wire (0x8F 0x01),
    // not 1. Reading the fields below at a fixed +1 offset silently pulled
    // in the wrong bytes (e.g. logging CompressionThreshold as 257 and
    // CompressionAlgorithm as 65280 instead of the real 1 / 65535) even
    // though the bytes actually sent to the client were correct. Skip past
    // the varint properly instead of assuming its width.
    size_t headerOffset = 1;
    while (headerOffset < packet.size() && (packet[headerOffset - 1] & 0x80))
        headerOffset++;

    cout << "  Packet ID:               0x8F\n";
    cout << "  CompressionThreshold:    " << (*(uint16_t*)(packet.data() + headerOffset)) << "\n";
    cout << "  CompressionAlgorithm:    " << (*(uint16_t*)(packet.data() + headerOffset + 2)) << "\n";
    cout << "  ClientThrottleEnabled:   " << (packet[headerOffset + 4] ? "true" : "false") << "\n";
    cout << "  ClientThrottleThreshold: " << (int)packet[headerOffset + 5] << "\n";
    cout << "  ClientThrottleScalar:    " << (*(float*)(packet.data() + headerOffset + 6)) << "\n";
    cout << "  SctpRecoveryProfile:     " << (int)packet[headerOffset + 10] << "\n";
    cout << "  Size: " << packet.size() << " bytes\n";
    cout << "===========================================\n";

    // Layer 2 — read real values from payload bytes.
    // payload[0..n]   = VarInt length of the packet that follows
    // payload[n+1..]  = packet bytes
    size_t offset = 0;
    uint32_t varlen = 0;
    int shift = 0;
    while (offset < payload.size()) {
        uint8_t b = payload[offset++];
        varlen |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
    }

    cout << "===========================================\n";
    cout << "Batch Wrapper (Layer 2)\n";
    cout << "===========================================\n";
    cout << "  Packet Length (VarInt): " << varlen << "\n";
    cout << "  Total Size:             " << payload.size() << " bytes\n";
    cout << "===========================================\n";
}
