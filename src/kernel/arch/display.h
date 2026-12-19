#ifndef FEATHEROS_ARCH_DISPLAY_H
#define FEATHEROS_ARCH_DISPLAY_H

#include "kernel/display/backend.h"

// The screen backend this machine offers: a virtio-gpu on either architecture, else QEMU's ramfb
// through fw_cfg on AArch64; none otherwise on x86-64, whose firmware takes the mode the
// bootloader asks for.
namespace FeatherOS::Arch::Display
{

// Looks for the device and checks that it can be used; null when there is none. It allocates
// nothing and waits for nothing, and its objects live for the rest of the boot, so frames must
// outlive the backend. Called at most
// once, and only when the firmware's screen is not the wanted size.
FeatherOS::Display::Backend* FindBackend(const void* platform_data,
                                         FeatherOS::Display::FrameSource& frames);

} // namespace FeatherOS::Arch::Display

#endif
