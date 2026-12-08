#ifndef FEATHEROS_USER_DESKTOP_WIRE_DECODER_H
#define FEATHEROS_USER_DESKTOP_WIRE_DECODER_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Wire
{

enum class DecodeStatus : uint8_t
{
    Need,
    Ready,
    Bad,
};

// Holds up to MaxMessageSize bytes, so at most one partial message beside any whole ones. The
// header is checked as soon as it is complete: its size, its opcode for this direction, the size
// the opcode needs and the object rule. Strings are checked when the message is whole. Once Bad,
// always Bad, and Feed takes nothing more.
class Decoder
{
public:
    explicit Decoder(Direction direction);

    // Returns the number of bytes taken, less than length when the buffer is full: call Next until
    // it says Need, then Feed the rest.
    size_t Feed(const uint8_t* bytes, size_t length);
    DecodeStatus Next(Message* message);

    // No byte is buffered, whole message or part of one.
    bool Empty() const;
    bool Failed() const;

private:
    DecodeStatus CheckHeader(const Layout** layout, uint32_t* size);

    Direction m_direction;
    bool m_bad;
    size_t m_head;
    size_t m_length;
    uint8_t m_buffer[MaxMessageSize];
};

} // namespace FeatherOS::Desktop::Wire

#endif
