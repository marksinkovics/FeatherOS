#include "backtrace.h"

namespace FeatherOS::Backtrace
{

size_t WalkFrames(uint64_t frame_pointer, StackWindow window, uint64_t* addresses, size_t capacity)
{
    size_t count = 0;
    while (count < capacity && (frame_pointer & 7) == 0 && frame_pointer >= window.low &&
           frame_pointer <= window.high && window.high - frame_pointer >= 16)
    {
        const auto* frame = reinterpret_cast<const uint64_t*>(frame_pointer);
        const uint64_t next = frame[0];
        const uint64_t return_address = frame[1];
        if (return_address == 0)
        {
            break;
        }
        addresses[count++] = return_address;
        if (next <= frame_pointer)
        {
            break;
        }
        frame_pointer = next;
    }
    return count;
}

} // namespace FeatherOS::Backtrace
