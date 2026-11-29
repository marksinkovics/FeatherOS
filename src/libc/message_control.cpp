#include "libc/message_control.h"

#include <string.h>

namespace FeatherOS::LibC
{

namespace
{

constexpr size_t LengthOffset = 0;
constexpr size_t LevelOffset = 8;
constexpr size_t TypeOffset = 12;

} // namespace

RightsStatus FindRights(const void* control, size_t length, int32_t* numbers, uint32_t* count)
{
    *count = 0;
    if (control == nullptr || length == 0)
    {
        return RightsStatus::None;
    }
    const auto* bytes = static_cast<const uint8_t*>(control);
    bool found = false;
    size_t offset = 0;
    while (length - offset >= ControlHeaderSize)
    {
        size_t message_length;
        int level;
        int type;
        memcpy(&message_length, bytes + offset + LengthOffset, sizeof(message_length));
        memcpy(&level, bytes + offset + LevelOffset, sizeof(level));
        memcpy(&type, bytes + offset + TypeOffset, sizeof(type));
        if (message_length < ControlHeaderSize || message_length > length - offset)
        {
            return RightsStatus::Invalid;
        }
        const size_t data = message_length - ControlHeaderSize;
        if (level != ControlLevelSocket || type != ControlTypeRights || found ||
            data % sizeof(int32_t) != 0 || data / sizeof(int32_t) > MaximumRights)
        {
            return RightsStatus::Invalid;
        }
        found = true;
        *count = static_cast<uint32_t>(data / sizeof(int32_t));
        memcpy(numbers, bytes + offset + ControlHeaderSize, data);
        const size_t next = ControlAlign(message_length);
        if (next >= length - offset)
        {
            break;
        }
        offset += next;
    }
    // Bytes left over that cannot hold a header end the scan, as CMSG_NXTHDR does.
    return found ? RightsStatus::Found : RightsStatus::None;
}

uint32_t RightsCapacity(size_t length)
{
    if (length < ControlHeaderSize)
    {
        return 0;
    }
    const size_t fit = (length - ControlHeaderSize) / sizeof(int32_t);
    return fit < MaximumRights ? static_cast<uint32_t>(fit) : MaximumRights;
}

size_t BuildRights(void* control, size_t length, const int32_t* numbers, uint32_t count)
{
    // Built whole and cut to the caller's buffer.
    uint8_t bytes[ControlSpace(MaximumRights * sizeof(int32_t))] = {};
    const size_t data = count * sizeof(int32_t);
    const size_t message_length = ControlLength(data);
    const int level = ControlLevelSocket;
    const int type = ControlTypeRights;
    memcpy(bytes + LengthOffset, &message_length, sizeof(message_length));
    memcpy(bytes + LevelOffset, &level, sizeof(level));
    memcpy(bytes + TypeOffset, &type, sizeof(type));
    memcpy(bytes + ControlHeaderSize, numbers, data);
    const size_t space = ControlSpace(data);
    const size_t used = length < space ? length : space;
    memcpy(control, bytes, used);
    return used;
}

bool NextControl(const void* control, size_t length, size_t offset, size_t* next)
{
    if (control == nullptr || offset > length || length - offset < ControlHeaderSize)
    {
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(control);
    const size_t remaining = length - offset;
    size_t message_length;
    memcpy(&message_length, bytes + offset + LengthOffset, sizeof(message_length));
    if (message_length < ControlHeaderSize || message_length > remaining)
    {
        return false;
    }
    const size_t step = ControlAlign(message_length);
    if (remaining < step || remaining - step < ControlHeaderSize)
    {
        return false;
    }
    const size_t after = remaining - step;
    size_t next_length;
    memcpy(&next_length, bytes + offset + step + LengthOffset, sizeof(next_length));
    if (next_length > after || ControlAlign(next_length) > after)
    {
        return false;
    }
    *next = offset + step;
    return true;
}

bool TotalLength(const Vector* vectors, size_t count, size_t limit, size_t* total,
                 size_t* non_empty)
{
    size_t sum = 0;
    size_t full = 0;
    for (size_t index = 0; index < count; ++index)
    {
        if (vectors[index].length > limit - sum)
        {
            return false;
        }
        sum += vectors[index].length;
        full += vectors[index].length > 0 ? 1 : 0;
    }
    *total = sum;
    if (non_empty != nullptr)
    {
        *non_empty = full;
    }
    return true;
}

void GatherVectors(const Vector* vectors, size_t count, void* destination)
{
    auto* out = static_cast<uint8_t*>(destination);
    for (size_t index = 0; index < count; ++index)
    {
        memcpy(out, vectors[index].base, vectors[index].length);
        out += vectors[index].length;
    }
}

} // namespace FeatherOS::LibC
