#ifndef FEATHEROS_USER_DESKTOP_SESSION_FRAME_H
#define FEATHEROS_USER_DESKTOP_SESSION_FRAME_H

#include "user/desktop/wire/decoder.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// Frames of the control channel and of `feather-session`: the window protocol's 8-byte header
// (opcode, size, object, the object always 0) and 4-byte fields, one fixed string at most. Each
// channel has its own list of layouts, one per direction.
constexpr uint32_t MaxFrameSize = 280;

struct FrameLayout
{
    uint16_t opcode;
    uint16_t body_size;
    uint16_t string_offset;
    uint16_t string_length; // 0 for no string
};

struct Frame
{
    uint16_t opcode;
    alignas(4) uint8_t body[MaxFrameSize - Wire::HeaderSize];
    uint16_t body_size;
};

// A write the compiler may not remove.
void WipeBytes(void* at, size_t size);

// Checks the header as soon as it is complete (size, opcode in this list, the size the opcode
// needs, object 0) and the string when the frame is whole. Once Bad, always Bad. Bytes taken out of
// the buffer are zeroed in it.
class FrameDecoder
{
public:
    FrameDecoder(const FrameLayout* layouts, size_t count);

    // The number of bytes taken, less than length when the buffer is full: call Next until it
    // says Need, then Feed the rest.
    size_t Feed(const uint8_t* bytes, size_t length);
    Wire::DecodeStatus Next(Frame* frame);
    // Drops and zeroes everything buffered.
    void Wipe();

    bool Empty() const;
    bool Failed() const;

private:
    const FrameLayout* Find(uint16_t opcode) const;

    const FrameLayout* m_layouts;
    size_t m_count;
    bool m_bad;
    size_t m_head;
    size_t m_length;
    uint8_t m_buffer[MaxFrameSize];
};

// The frame's size, or 0 when the opcode is not in the list, the body is not its size, its string
// is not valid or there is no room.
size_t EncodeFrame(const FrameLayout* layouts, size_t count, uint16_t opcode, const void* body,
                   size_t body_size, uint8_t* out, size_t capacity);

} // namespace FeatherOS::Desktop::Session

#endif
