#include "kernel/display/backend.h"

namespace FeatherOS::Display
{

uint64_t Backend::MaxBackBufferBytes() const
{
    return 0;
}

uint32_t Backend::ModeCount() const
{
    return 0;
}

bool Backend::ModeAt(uint32_t index, Size* size) const
{
    (void)index;
    (void)size;
    return false;
}

bool Backend::CanChangeMode() const
{
    return false;
}

bool Backend::PollPreferredMode(Size* size)
{
    (void)size;
    return false;
}

void Backend::AcceptHostSize() {}

void Backend::Present(const Rect& rect)
{
    (void)rect;
}

uint32_t Backend::FramePeriodMicros() const
{
    return 0;
}

} // namespace FeatherOS::Display
