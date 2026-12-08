#include "libc/local_address.h"

#include <string.h>

namespace FeatherOS::LibC
{

bool ToLocalAddress(const void* address, size_t length, User::LocalSocketAddress* result)
{
    *result = {};
    if (address == nullptr || length < LocalAddressPathOffset)
    {
        return false;
    }
    result->family = static_cast<uint16_t>(User::SocketFamilyLocal);
    size_t name = length - LocalAddressPathOffset;
    if (name > LocalAddressPathSize)
    {
        name = LocalAddressPathSize;
    }
    result->length = static_cast<uint16_t>(name);
    memcpy(result->name, static_cast<const char*>(address) + LocalAddressPathOffset, name);
    return true;
}

size_t FromLocalAddress(const User::LocalSocketAddress& source, void* address, size_t capacity)
{
    uint8_t bytes[LocalAddressPathOffset + LocalAddressPathSize] = {};
    const uint16_t family = source.family;
    memcpy(bytes, &family, sizeof(family));
    size_t name = source.length;
    if (name > User::MaximumLocalNameLength)
    {
        name = User::MaximumLocalNameLength;
    }
    memcpy(bytes + LocalAddressPathOffset, source.name, name);
    const size_t size = LocalAddressPathOffset + name;
    memcpy(address, bytes, capacity < size ? capacity : size);
    return size;
}

} // namespace FeatherOS::LibC
