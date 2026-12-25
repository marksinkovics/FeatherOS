#include "git_pktline.h"

#include <stdio.h>

namespace FeatherOS::User::Git
{

namespace
{

int HexValue(char character)
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F')
    {
        return character - 'A' + 10;
    }
    return -1;
}

} // namespace

PacketKind DecodeHeader(const char header[4], size_t* length)
{
    size_t value = 0;
    for (int index = 0; index < 4; ++index)
    {
        const int digit = HexValue(header[index]);
        if (digit < 0)
        {
            return PacketKind::Invalid;
        }
        value = value * 16 + static_cast<size_t>(digit);
    }
    *length = value;
    switch (value)
    {
    case 0:
        return PacketKind::Flush;
    case 1:
        return PacketKind::Delimiter;
    case 2:
        return PacketKind::ResponseEnd;
    case 3:
        return PacketKind::Invalid;
    default:
        return value > MaximumPacketLength ? PacketKind::Invalid : PacketKind::Data;
    }
}

Packet ParsePacket(const char* data, size_t length)
{
    Packet packet = {PacketKind::Incomplete, nullptr, 0, 0};
    if (length < 4)
    {
        return packet;
    }
    size_t total = 0;
    const PacketKind kind = DecodeHeader(data, &total);
    if (kind == PacketKind::Invalid)
    {
        packet.kind = kind;
        return packet;
    }
    if (kind != PacketKind::Data)
    {
        return {kind, data + 4, 0, 4};
    }
    if (length < total)
    {
        return packet;
    }
    return {PacketKind::Data, data + 4, total - 4, total};
}

bool AppendPacket(std::string* out, const char* payload, size_t length)
{
    if (length + 4 > MaximumPacketLength)
    {
        return false;
    }
    char header[5];
    snprintf(header, sizeof(header), "%04x", static_cast<unsigned>(length + 4));
    out->append(header, 4);
    out->append(payload, length);
    return true;
}

void AppendFlush(std::string* out)
{
    out->append("0000", 4);
}

} // namespace FeatherOS::User::Git
