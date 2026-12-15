#include "probe_protocol.h"

#include "auth/sha256.h"

namespace FeatherOS::User::Probe
{
namespace
{

uint64_t ReadBig64(const uint8_t* data)
{
    uint64_t value = 0;
    for (size_t index = 0; index < 8; ++index)
    {
        value = (value << 8) | data[index];
    }
    return value;
}

void WriteBig64(uint8_t* data, uint64_t value)
{
    for (size_t index = 0; index < 8; ++index)
    {
        data[7 - index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

int HexDigit(char character)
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

bool StartsWith(const char* line, size_t length, const char* prefix, size_t* skip)
{
    size_t index = 0;
    for (; prefix[index] != '\0'; ++index)
    {
        if (index == length || line[index] != prefix[index])
        {
            return false;
        }
    }
    *skip = index;
    return true;
}

} // namespace

void WriteBig32(uint8_t* data, uint32_t value)
{
    data[0] = static_cast<uint8_t>(value >> 24);
    data[1] = static_cast<uint8_t>(value >> 16);
    data[2] = static_cast<uint8_t>(value >> 8);
    data[3] = static_cast<uint8_t>(value);
}

uint32_t ReadBig32(const uint8_t* data)
{
    return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
           (static_cast<uint32_t>(data[2]) << 8) | data[3];
}

Session::Session(const uint8_t (&secret)[SecretSize], const uint8_t (&nonce)[NonceSize])
{
    for (size_t index = 0; index < SecretSize; ++index)
    {
        secret_[index] = secret[index];
    }
    for (size_t index = 0; index < NonceSize; ++index)
    {
        nonce_[index] = nonce[index];
    }
}

Session::~Session()
{
    Auth::SecureZero(secret_, sizeof(secret_));
}

void Session::Mac(const uint8_t* data, size_t length, uint8_t (&mac)[MacSize]) const
{
    uint8_t pad[Auth::Sha256BlockSize];
    for (size_t index = 0; index < sizeof(pad); ++index)
    {
        pad[index] = static_cast<uint8_t>((index < SecretSize ? secret_[index] : 0) ^ 0x36);
    }
    Auth::Sha256 inner;
    inner.Update(pad, sizeof(pad));
    inner.Update(nonce_, NonceSize);
    inner.Update(data, length);
    uint8_t inner_digest[Auth::Sha256DigestSize];
    inner.Finish(inner_digest);
    for (size_t index = 0; index < sizeof(pad); ++index)
    {
        pad[index] = static_cast<uint8_t>((index < SecretSize ? secret_[index] : 0) ^ 0x5c);
    }
    Auth::Sha256 outer;
    outer.Update(pad, sizeof(pad));
    outer.Update(inner_digest, sizeof(inner_digest));
    outer.Finish(mac);
    Auth::SecureZero(pad, sizeof(pad));
}

size_t Session::Hello(uint8_t* payload, size_t capacity) const
{
    if (capacity < 1 + NonceSize)
    {
        return 0;
    }
    payload[0] = 'H';
    for (size_t index = 0; index < NonceSize; ++index)
    {
        payload[1 + index] = nonce_[index];
    }
    return 1 + NonceSize;
}

Verdict Session::AcceptCommand(uint8_t* payload, size_t length, Command* command)
{
    if (length == 1 && payload[0] == 'P')
    {
        return Verdict::Ping;
    }
    if (length < CommandHeader + MacSize || length > CommandHeader + MaximumCommand + MacSize ||
        payload[0] != 'C')
    {
        return Verdict::Malformed;
    }
    const size_t signed_length = length - MacSize;
    uint8_t mac[MacSize];
    Mac(payload, signed_length, mac);
    if (!Auth::Equal(mac, payload + signed_length, MacSize))
    {
        return Verdict::BadMac;
    }
    const uint64_t sequence = ReadBig64(payload + 1);
    if (sequence <= last_sequence_)
    {
        return Verdict::Replayed;
    }
    const uint32_t timeout = ReadBig32(payload + 9);
    const size_t text_length = signed_length - CommandHeader;
    for (size_t index = 0; index < text_length; ++index)
    {
        if (payload[CommandHeader + index] == 0)
        {
            return Verdict::Malformed;
        }
    }
    last_sequence_ = sequence;
    payload[signed_length] = 0;
    command->sequence = sequence;
    command->timeout_seconds =
        timeout == 0 || timeout > MaximumTimeoutSeconds ? MaximumTimeoutSeconds : timeout;
    command->text = reinterpret_cast<const char*>(payload + CommandHeader);
    command->length = text_length;
    return Verdict::Accepted;
}

size_t Session::SealResult(uint8_t* payload, size_t capacity, uint64_t sequence, int32_t status,
                           size_t output_length) const
{
    if (output_length > MaximumOutput || capacity < ResultHeader + output_length + MacSize)
    {
        return 0;
    }
    payload[0] = 'R';
    WriteBig64(payload + 1, sequence);
    WriteBig32(payload + 9, static_cast<uint32_t>(status));
    const size_t signed_length = ResultHeader + output_length;
    uint8_t mac[MacSize];
    Mac(payload, signed_length, mac);
    for (size_t index = 0; index < MacSize; ++index)
    {
        payload[signed_length + index] = mac[index];
    }
    return signed_length + MacSize;
}

bool ParseSecret(const char* text, uint8_t (&secret)[SecretSize])
{
    for (size_t index = 0; index < SecretSize; ++index)
    {
        const int high = HexDigit(text[2 * index]);
        const int low = high < 0 ? -1 : HexDigit(text[(2 * index) + 1]);
        if (low < 0)
        {
            return false;
        }
        secret[index] = static_cast<uint8_t>((high << 4) | low);
    }
    return text[2 * SecretSize] == '\0';
}

bool ParseAddress(const char* text, size_t length, Settings* settings)
{
    size_t colon = length;
    for (size_t index = 0; index < length; ++index)
    {
        if (text[index] == ':')
        {
            colon = index;
        }
    }
    const size_t port_length = colon < length ? length - colon - 1 : 0;
    if (colon == 0 || colon >= sizeof(settings->host) || port_length == 0 ||
        port_length >= sizeof(settings->port))
    {
        return false;
    }
    for (size_t index = 0; index < colon; ++index)
    {
        settings->host[index] = text[index];
    }
    settings->host[colon] = '\0';
    uint32_t port = 0;
    for (size_t index = 0; index < port_length; ++index)
    {
        const char digit = text[colon + 1 + index];
        if (digit < '0' || digit > '9')
        {
            return false;
        }
        port = (port * 10) + static_cast<uint32_t>(digit - '0');
        settings->port[index] = digit;
    }
    settings->port[port_length] = '\0';
    return port > 0 && port < 65536;
}

bool ParseSettings(const char* text, size_t length, Settings* settings)
{
    bool address = false;
    bool secret = false;
    size_t start = 0;
    while (start < length)
    {
        size_t end = start;
        while (end < length && text[end] != '\n')
        {
            ++end;
        }
        size_t line_end = end;
        if (line_end > start && text[line_end - 1] == '\r')
        {
            --line_end;
        }
        const char* line = text + start;
        const size_t line_length = line_end - start;
        size_t skip = 0;
        if (StartsWith(line, line_length, "address=", &skip))
        {
            address = ParseAddress(line + skip, line_length - skip, settings);
        }
        else if (StartsWith(line, line_length, "secret=", &skip))
        {
            char hex[(2 * SecretSize) + 1] = {};
            secret = line_length - skip == 2 * SecretSize;
            for (size_t index = 0; secret && index < 2 * SecretSize; ++index)
            {
                hex[index] = line[skip + index];
            }
            secret = secret && ParseSecret(hex, settings->secret);
            Auth::SecureZero(hex, sizeof(hex));
        }
        else if (line_length != 0 && line[0] != '#')
        {
            return false;
        }
        start = end + 1;
    }
    return address && secret;
}

} // namespace FeatherOS::User::Probe
