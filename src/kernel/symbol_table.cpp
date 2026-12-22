#include "symbol_table.h"

namespace FeatherOS::Symbols
{
namespace
{

template <typename T> T ReadAt(const uint8_t* table, size_t offset)
{
    T value;
    __builtin_memcpy(&value, table + offset, sizeof(T));
    return value;
}

} // namespace

bool Lookup(const uint8_t* table, size_t size, uint64_t address, const char** name,
            uint64_t* offset)
{
    if (table == nullptr || size < sizeof(Header))
    {
        return false;
    }
    const Header header = ReadAt<Header>(table, 0);
    if (header.magic != Magic || header.count == 0 || header.strings_offset > size ||
        header.strings_offset < sizeof(Header) ||
        (header.strings_offset - sizeof(Header)) / sizeof(Entry) < header.count ||
        address < header.base)
    {
        return false;
    }
    const uint64_t relative = address - header.base;
    uint32_t low = 0;
    uint32_t high = header.count;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        const Entry entry = ReadAt<Entry>(table, sizeof(Header) + middle * sizeof(Entry));
        if (entry.address_offset <= relative)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    const Entry found = ReadAt<Entry>(table, sizeof(Header) + low * sizeof(Entry));
    if (found.address_offset > relative)
    {
        return false;
    }
    uint64_t end = static_cast<uint64_t>(found.address_offset) + found.size;
    if (found.size == 0)
    {
        if (low + 1 < header.count)
        {
            const Entry next = ReadAt<Entry>(table, sizeof(Header) + (low + 1) * sizeof(Entry));
            end = next.address_offset;
        }
        else
        {
            end = relative + 1;
        }
    }
    if (relative >= end || header.strings_offset + static_cast<uint64_t>(found.name_offset) >= size)
    {
        return false;
    }
    const char* text =
        reinterpret_cast<const char*>(table) + header.strings_offset + found.name_offset;
    const size_t room = size - header.strings_offset - found.name_offset;
    size_t length = 0;
    while (length < room && text[length] != '\0')
    {
        ++length;
    }
    if (length == room)
    {
        return false;
    }
    *name = text;
    *offset = relative - found.address_offset;
    return true;
}

} // namespace FeatherOS::Symbols
