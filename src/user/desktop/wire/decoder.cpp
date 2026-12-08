#include "user/desktop/wire/decoder.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

uint32_t ReadU16(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | static_cast<uint32_t>(bytes[1]) << 8;
}

uint32_t ReadU32(const uint8_t* bytes)
{
    return ReadU16(bytes) | ReadU16(bytes + 2) << 16;
}

} // namespace

Decoder::Decoder(Direction direction)
    : m_direction(direction), m_bad(false), m_head(0), m_length(0), m_buffer{}
{
}

size_t Decoder::Feed(const uint8_t* bytes, size_t length)
{
    if (m_bad)
    {
        return 0;
    }
    if (m_head != 0)
    {
        for (size_t index = m_head; index < m_length; ++index)
        {
            m_buffer[index - m_head] = m_buffer[index];
        }
        m_length -= m_head;
        m_head = 0;
    }
    size_t take = MaxMessageSize - m_length;
    if (length < take)
    {
        take = length;
    }
    for (size_t index = 0; index < take; ++index)
    {
        m_buffer[m_length + index] = bytes[index];
    }
    m_length += take;
    return take;
}

DecodeStatus Decoder::CheckHeader(const Layout** layout, uint32_t* size)
{
    const uint8_t* at = m_buffer + m_head;
    const uint32_t opcode = ReadU16(at);
    *size = ReadU16(at + 2);
    const uint32_t object = ReadU32(at + 4);
    if (!ValidFrameSize(*size))
    {
        return DecodeStatus::Bad;
    }
    *layout = FindLayout(static_cast<uint16_t>(opcode));
    if (*layout == nullptr || (*layout)->direction != m_direction ||
        *size != HeaderSize + (*layout)->body_size)
    {
        return DecodeStatus::Bad;
    }
    if (((*layout)->object == ObjectRule::None) != (object == 0))
    {
        return DecodeStatus::Bad;
    }
    return DecodeStatus::Need;
}

DecodeStatus Decoder::Next(Message* message)
{
    if (m_bad)
    {
        return DecodeStatus::Bad;
    }
    if (m_length - m_head < HeaderSize)
    {
        return DecodeStatus::Need;
    }
    const Layout* layout = nullptr;
    uint32_t size = 0;
    if (CheckHeader(&layout, &size) == DecodeStatus::Bad)
    {
        m_bad = true;
        return DecodeStatus::Bad;
    }
    if (m_length - m_head < size)
    {
        return DecodeStatus::Need;
    }
    const uint8_t* at = m_buffer + m_head;
    const uint32_t object = ReadU32(at + 4);
    if (!ValidBody(*layout, object, at + HeaderSize, size - HeaderSize))
    {
        m_bad = true;
        return DecodeStatus::Bad;
    }
    auto* out = reinterpret_cast<uint8_t*>(&message->body);
    for (size_t index = 0; index < sizeof(Body); ++index)
    {
        out[index] = index < layout->body_size ? at[HeaderSize + index] : 0;
    }
    message->opcode = layout->opcode;
    message->object = object;
    m_head += size;
    return DecodeStatus::Ready;
}

bool Decoder::Empty() const
{
    return m_head == m_length;
}

bool Decoder::Failed() const
{
    return m_bad;
}

} // namespace FeatherOS::Desktop::Wire
