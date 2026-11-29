#include "user/desktop/wire/encoder.h"

namespace FeatherOS::Desktop::Wire
{

size_t EncodeRaw(Opcode opcode, uint32_t object, const void* body, size_t body_size, uint8_t* out,
                 size_t capacity)
{
    const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
    if (layout == nullptr)
    {
        return 0;
    }
    const auto* bytes = static_cast<const uint8_t*>(body);
    if (!ValidBody(*layout, object, bytes, body_size))
    {
        return 0;
    }
    const size_t size = HeaderSize + body_size;
    if (size > capacity)
    {
        return 0;
    }
    const uint16_t code = static_cast<uint16_t>(opcode);
    out[0] = static_cast<uint8_t>(code);
    out[1] = static_cast<uint8_t>(code >> 8);
    out[2] = static_cast<uint8_t>(size);
    out[3] = static_cast<uint8_t>(size >> 8);
    for (size_t index = 0; index < 4; ++index)
    {
        out[4 + index] = static_cast<uint8_t>(object >> (8 * index));
    }
    for (size_t index = 0; index < body_size; ++index)
    {
        out[HeaderSize + index] = bytes[index];
    }
    return size;
}

size_t Encode(const Message& message, uint8_t* out, size_t capacity)
{
    const Layout* layout = FindLayout(static_cast<uint16_t>(message.opcode));
    if (layout == nullptr)
    {
        return 0;
    }
    return EncodeRaw(message.opcode, message.object,
                     layout->body_size == 0 ? nullptr : &message.body, layout->body_size, out,
                     capacity);
}

} // namespace FeatherOS::Desktop::Wire
