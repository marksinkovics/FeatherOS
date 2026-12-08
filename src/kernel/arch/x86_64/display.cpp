#include "kernel/arch/display.h"

namespace FeatherOS::Arch::Display
{

FeatherOS::Display::Backend* FindBackend(const void* platform_data,
                                         FeatherOS::Display::FrameSource& frames)
{
    (void)platform_data;
    (void)frames;
    return nullptr;
}

} // namespace FeatherOS::Arch::Display
