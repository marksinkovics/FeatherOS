#include "kernel/arch/display.h"

#include "kernel/display/virtio_gpu_pci.h"

namespace FeatherOS::Arch::Display
{

FeatherOS::Display::Backend* FindBackend(const void* platform_data,
                                         FeatherOS::Display::FrameSource& frames)
{
    return FeatherOS::Display::FindVirtioGpu(platform_data, frames);
}

} // namespace FeatherOS::Arch::Display
