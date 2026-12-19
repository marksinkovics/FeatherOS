#ifndef FEATHEROS_DISPLAY_VIRTIO_GPU_PCI_H
#define FEATHEROS_DISPLAY_VIRTIO_GPU_PCI_H

#include "kernel/display/backend.h"

namespace FeatherOS::Display
{

constexpr uint16_t VirtioGpuDeviceType = 16;

// Looks for a virtio-gpu PCI function and brings it up as a display backend; null when there is
// none or it does not answer. Allocates only from frames' allocator and waits only by spinning,
// since the scheduler is not running. Called at most once; the objects live for the boot.
Backend* FindVirtioGpu(const void* platform_data, FrameSource& frames);

} // namespace FeatherOS::Display

#endif
