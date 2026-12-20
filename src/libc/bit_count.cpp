#include "libc/bit_count.h"

namespace FeatherOS::LibC
{

// Without a popcount instruction in the target flags, __builtin_popcount calls __popcountdi2,
// which is built on this, so the count uses only shifts, masks and one multiply.
int PopCount64(uint64_t value)
{
    value -= (value >> 1) & 0x5555555555555555ULL;
    value = (value & 0x3333333333333333ULL) + ((value >> 2) & 0x3333333333333333ULL);
    value = (value + (value >> 4)) & 0x0F0F0F0F0F0F0F0FULL;
    return static_cast<int>((value * 0x0101010101010101ULL) >> 56);
}

} // namespace FeatherOS::LibC
