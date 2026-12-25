#ifndef FEATHEROS_USER_GIT_PKTLINE_H
#define FEATHEROS_USER_GIT_PKTLINE_H

#include <stddef.h>
#include <string>

// Git's pkt-line framing: four hex digits give the packet's length with the header, and 0000,
// 0001 and 0002 are the flush, delimiter and response-end packets.
namespace FeatherOS::User::Git
{

constexpr size_t MaximumPacketLength = 65520;

enum class PacketKind
{
    Data,
    Flush,
    Delimiter,
    ResponseEnd,
    // The data is shorter than the packet its header announces.
    Incomplete,
    Invalid,
};

struct Packet
{
    PacketKind kind;
    const char* payload;
    size_t payload_length;
    // Bytes the packet takes, header included.
    size_t size;
};

// Decodes four header characters. For Data, length is the packet's whole length.
PacketKind DecodeHeader(const char header[4], size_t* length);
Packet ParsePacket(const char* data, size_t length);
// False when the payload does not fit in a packet.
bool AppendPacket(std::string* out, const char* payload, size_t length);
void AppendFlush(std::string* out);

} // namespace FeatherOS::User::Git

#endif
