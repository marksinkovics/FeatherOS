#ifndef FEATHEROS_TESTS_FRAMEBUFFER_SUPPORT_H
#define FEATHEROS_TESTS_FRAMEBUFFER_SUPPORT_H

#include <limine.h>

#include "kernel/display/display.h"
#include "kernel/framebuffer/framebuffer.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace FramebufferSupport
{

// What the kernel does at boot with the bootloader's descriptor: 0 for one it cannot draw on.
inline size_t RequiredBytes(const limine_framebuffer& descriptor)
{
    FeatherOS::Display::Screen screen;
    return FeatherOS::Display::FromBootloader(&descriptor, &screen)
               ? Framebuffer::RequiredBytes(screen)
               : 0;
}

inline bool Init(Framebuffer& framebuffer, const limine_framebuffer& descriptor,
                 uint8_t* back_buffer, size_t capacity)
{
    FeatherOS::Display::Screen screen;
    return FeatherOS::Display::FromBootloader(&descriptor, &screen) &&
           framebuffer.init(screen, back_buffer, capacity);
}

// The back buffer the kernel allocates at boot, here owned for the rest of the test run so that
// a Framebuffer never outlives it.
inline bool Init(Framebuffer& framebuffer, limine_framebuffer& descriptor)
{
    static std::vector<std::unique_ptr<std::vector<uint8_t>>> buffers;
    const size_t required = RequiredBytes(descriptor);
    buffers.push_back(std::make_unique<std::vector<uint8_t>>(required));
    return Init(framebuffer, descriptor, buffers.back()->data(), required);
}

} // namespace FramebufferSupport

#endif
