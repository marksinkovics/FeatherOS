#include "reader.h"

namespace FeatherOS::Image
{

Reader::Reader(const uint8_t* bytes, size_t count) : m_bytes(bytes), m_count(count) {}

// Compares against the bytes left: `m_offset + count` could wrap.
bool Reader::Need(size_t count) const
{
    return count <= m_count - m_offset;
}

bool Reader::Skip(size_t count)
{
    if (!Need(count))
    {
        return false;
    }
    m_offset += count;
    return true;
}

const uint8_t* Reader::Take(size_t count)
{
    if (!Need(count))
    {
        return nullptr;
    }
    const uint8_t* bytes = m_bytes + m_offset;
    m_offset += count;
    return bytes;
}

bool Reader::U8(uint8_t* value)
{
    const uint8_t* bytes = Take(1);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = bytes[0];
    return true;
}

bool Reader::U16Le(uint16_t* value)
{
    const uint8_t* bytes = Take(2);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
    return true;
}

bool Reader::U32Le(uint32_t* value)
{
    const uint8_t* bytes = Take(4);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
             (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
    return true;
}

bool Reader::U32Be(uint32_t* value)
{
    const uint8_t* bytes = Take(4);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
             (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
    return true;
}

size_t Reader::Offset() const
{
    return m_offset;
}

size_t Reader::Left() const
{
    return m_count - m_offset;
}

} // namespace FeatherOS::Image
