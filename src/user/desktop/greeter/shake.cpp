#include "user/desktop/greeter/shake.h"

namespace FeatherOS::Desktop::Greeter
{

namespace
{

constexpr uint32_t CycleMs = 120;

// Integer a + (b - a) * n / d, rounded to the nearest with halves away from zero.
int32_t Lerp(int32_t a, int32_t b, int32_t n, int32_t d)
{
    const int32_t numerator = (b - a) * n;
    const int32_t half = d / 2;
    const int32_t scaled = numerator >= 0 ? (numerator + half) / d : -((-numerator + half) / d);
    return a + scaled;
}

} // namespace

int32_t ShakeOffset(uint32_t ms)
{
    if (ms >= ShakeMs)
    {
        return 0;
    }
    const int32_t t = static_cast<int32_t>(ms % CycleMs);
    if (t < 30)
    {
        return Lerp(0, -6, t, 30);
    }
    if (t < 90)
    {
        return Lerp(-6, 6, t - 30, 60);
    }
    return Lerp(6, 0, t - 90, 30);
}

} // namespace FeatherOS::Desktop::Greeter
