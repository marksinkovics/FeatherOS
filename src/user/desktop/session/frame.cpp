#include "user/desktop/session/frame.h"

#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Session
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

const FrameLayout* FindIn(const FrameLayout* layouts, size_t count, uint16_t opcode)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (layouts[index].opcode == opcode)
        {
            return &layouts[index];
        }
    }
    return nullptr;
}

bool ValidFrame(const FrameLayout& layout, const uint8_t* body)
{
    return layout.string_length == 0 ||
           Wire::ValidString(reinterpret_cast<const char*>(body) + layout.string_offset,
                             layout.string_length);
}

} // namespace

void WipeBytes(void* at, size_t size)
{
    volatile uint8_t* bytes = static_cast<uint8_t*>(at);
    for (size_t index = 0; index < size; ++index)
    {
        bytes[index] = 0;
    }
}

FrameDecoder::FrameDecoder(const FrameLayout* layouts, size_t count)
    : m_layouts(layouts), m_count(count), m_bad(false), m_head(0), m_length(0), m_buffer{}
{
}

const FrameLayout* FrameDecoder::Find(uint16_t opcode) const
{
    return FindIn(m_layouts, m_count, opcode);
}

size_t FrameDecoder::Feed(const uint8_t* bytes, size_t length)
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
        WipeBytes(m_buffer + m_length, m_head);
        m_head = 0;
    }
    size_t take = MaxFrameSize - m_length;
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

Wire::DecodeStatus FrameDecoder::Next(Frame* frame)
{
    if (m_bad)
    {
        return Wire::DecodeStatus::Bad;
    }
    if (m_length - m_head < Wire::HeaderSize)
    {
        return Wire::DecodeStatus::Need;
    }
    const uint8_t* at = m_buffer + m_head;
    const uint32_t size = ReadU16(at + 2);
    const FrameLayout* layout = Find(static_cast<uint16_t>(ReadU16(at)));
    if (layout == nullptr || size != Wire::HeaderSize + layout->body_size || size > MaxFrameSize ||
        ReadU32(at + 4) != 0)
    {
        m_bad = true;
        return Wire::DecodeStatus::Bad;
    }
    if (m_length - m_head < size)
    {
        return Wire::DecodeStatus::Need;
    }
    if (!ValidFrame(*layout, at + Wire::HeaderSize))
    {
        m_bad = true;
        return Wire::DecodeStatus::Bad;
    }
    frame->opcode = layout->opcode;
    frame->body_size = layout->body_size;
    for (size_t index = 0; index < sizeof(frame->body); ++index)
    {
        frame->body[index] = index < layout->body_size ? at[Wire::HeaderSize + index] : 0;
    }
    WipeBytes(m_buffer + m_head, size);
    m_head += size;
    return Wire::DecodeStatus::Ready;
}

void FrameDecoder::Wipe()
{
    WipeBytes(m_buffer, sizeof(m_buffer));
    m_head = 0;
    m_length = 0;
}

bool FrameDecoder::Empty() const
{
    return m_head == m_length;
}

bool FrameDecoder::Failed() const
{
    return m_bad;
}

size_t EncodeFrame(const FrameLayout* layouts, size_t count, uint16_t opcode, const void* body,
                   size_t body_size, uint8_t* out, size_t capacity)
{
    const FrameLayout* layout = FindIn(layouts, count, opcode);
    if (layout == nullptr || body_size != layout->body_size)
    {
        return 0;
    }
    const auto* bytes = static_cast<const uint8_t*>(body);
    if (body_size != 0 && (bytes == nullptr || !ValidFrame(*layout, bytes)))
    {
        return 0;
    }
    const size_t size = Wire::HeaderSize + body_size;
    if (size > capacity || size > MaxFrameSize)
    {
        return 0;
    }
    out[0] = static_cast<uint8_t>(opcode);
    out[1] = static_cast<uint8_t>(opcode >> 8);
    out[2] = static_cast<uint8_t>(size);
    out[3] = static_cast<uint8_t>(size >> 8);
    for (size_t index = 4; index < 8; ++index)
    {
        out[index] = 0;
    }
    for (size_t index = 0; index < body_size; ++index)
    {
        out[Wire::HeaderSize + index] = bytes[index];
    }
    return size;
}

} // namespace FeatherOS::Desktop::Session
