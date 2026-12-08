#ifndef FEATHEROS_USER_DESKTOP_WIRE_ENCODER_H
#define FEATHEROS_USER_DESKTOP_WIRE_ENCODER_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Wire
{

// Each returns the message's size, or 0 and writes nothing when the message could not be sent as
// it is: an unknown opcode, a body of the wrong size, a wrong object, a bad string or too little
// room. What the encoder writes the Decoder of the other direction accepts.
size_t EncodeRaw(Opcode opcode, uint32_t object, const void* body, size_t body_size, uint8_t* out,
                 size_t capacity);

size_t Encode(const Message& message, uint8_t* out, size_t capacity);

inline size_t EncodeBare(Opcode opcode, uint32_t object, uint8_t* out, size_t capacity)
{
    return EncodeRaw(opcode, object, nullptr, 0, out, capacity);
}

template <typename Body>
size_t Encode(uint32_t object, const Body& body, uint8_t* out, size_t capacity)
{
    return EncodeRaw(Body::Op, object, &body, sizeof(Body), out, capacity);
}

// A body that has an event's opcode of its own (EventOp): what the server relays under the other
// direction's opcode.
template <typename Body>
size_t EncodeRelayed(uint32_t object, const Body& body, uint8_t* out, size_t capacity)
{
    return EncodeRaw(Body::EventOp, object, &body, sizeof(Body), out, capacity);
}

} // namespace FeatherOS::Desktop::Wire

#endif
