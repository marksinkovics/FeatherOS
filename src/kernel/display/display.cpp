#include "kernel/display/display.h"

#include "kernel/memory/page_allocator.h"
#include "kernel/memory/dma.h"
#include "user/syscall_abi.h"

#include <limine.h>

namespace FeatherOS::Display
{
namespace
{

bool Fits(const limine_framebuffer* framebuffer)
{
    if (framebuffer == nullptr || framebuffer->address == nullptr || framebuffer->width == 0 ||
        framebuffer->height == 0 ||
        framebuffer->width > FeatherOS::User::MaximumFramebufferDimension ||
        framebuffer->height > FeatherOS::User::MaximumFramebufferDimension ||
        framebuffer->pitch > UINT32_MAX || framebuffer->memory_model != LIMINE_FRAMEBUFFER_RGB ||
        (framebuffer->bpp != 16 && framebuffer->bpp != 24 && framebuffer->bpp != 32))
    {
        return false;
    }
    const uint64_t bytes_per_pixel = (framebuffer->bpp + 7U) / 8U;
    const uint64_t bytes = framebuffer->pitch * framebuffer->height;
    return framebuffer->pitch >= framebuffer->width * bytes_per_pixel && bytes <= UINT32_MAX &&
           framebuffer->red_mask_size != 0 && framebuffer->red_mask_size <= 8 &&
           framebuffer->green_mask_size != 0 && framebuffer->green_mask_size <= 8 &&
           framebuffer->blue_mask_size != 0 && framebuffer->blue_mask_size <= 8 &&
           framebuffer->red_mask_shift + framebuffer->red_mask_size <= framebuffer->bpp &&
           framebuffer->green_mask_shift + framebuffer->green_mask_size <= framebuffer->bpp &&
           framebuffer->blue_mask_shift + framebuffer->blue_mask_size <= framebuffer->bpp;
}

bool Wanted(Size size)
{
    return size.width != 0 && size.height != 0;
}

bool AllocateBackBuffer(FrameSource& frames, uint64_t bytes, Memory::Dma::Buffer* buffer,
                        Setup* setup)
{
    if (bytes == 0 || bytes > UINT64_MAX - (Memory::PageSize - 1) ||
        !frames.Allocate(bytes, buffer))
    {
        return false;
    }
    setup->back_buffer = const_cast<uint8_t*>(buffer->address);
    setup->capacity =
        static_cast<size_t>((bytes + Memory::PageSize - 1) / Memory::PageSize * Memory::PageSize);
    return true;
}

Refusal TryBackend(Backend& backend, Size wanted, FrameSource& frames, Setup* setup)
{
    uint64_t bytes = backend.BackBufferBytes(wanted);
    if (bytes == 0)
    {
        return Refusal::Size;
    }
    if (backend.MaxBackBufferBytes() > bytes)
    {
        bytes = backend.MaxBackBufferBytes();
    }
    Memory::Dma::Buffer buffer;
    if (!AllocateBackBuffer(frames, bytes, &buffer, setup))
    {
        return Refusal::NoMemory;
    }
    Screen screen{};
    const Refusal refusal = backend.SetMode(wanted, &screen);
    if (refusal != Refusal::None)
    {
        frames.Free(buffer);
        setup->back_buffer = nullptr;
        setup->capacity = 0;
        return refusal;
    }
    setup->screen = screen;
    return Refusal::None;
}

Setup KeepFirmware(const Screen& firmware, Outcome outcome, Refusal refusal, FrameSource& frames)
{
    Setup setup{Outcome::None, Refusal::NoMemory, {}, nullptr, 0};
    Memory::Dma::Buffer buffer;
    const uint64_t bytes = static_cast<uint64_t>(firmware.pitch) * firmware.height;
    if (!AllocateBackBuffer(frames, bytes, &buffer, &setup))
    {
        return setup;
    }
    setup.outcome = outcome;
    setup.refusal = refusal;
    setup.screen = firmware;
    return setup;
}

} // namespace

bool FromBootloader(const limine_framebuffer* framebuffer, Screen* screen)
{
    if (screen == nullptr || !Fits(framebuffer))
    {
        return false;
    }
    *screen = {
        static_cast<uint8_t*>(framebuffer->address), static_cast<uint32_t>(framebuffer->width),
        static_cast<uint32_t>(framebuffer->height), static_cast<uint32_t>(framebuffer->pitch),
        PixelFormat{(framebuffer->bpp + 7U) / 8U, framebuffer->red_mask_size,
                    framebuffer->red_mask_shift, framebuffer->green_mask_size,
                    framebuffer->green_mask_shift, framebuffer->blue_mask_size,
                    framebuffer->blue_mask_shift}};
    return true;
}

bool WantsBackend(const Screen* firmware, Size wanted)
{
    return Wanted(wanted) && (firmware == nullptr || firmware->width != wanted.width ||
                              firmware->height != wanted.height);
}

Setup Open(const Screen* firmware, Size wanted, Backend* backend, FrameSource& frames)
{
    if (!WantsBackend(firmware, wanted))
    {
        if (firmware == nullptr)
        {
            return {Outcome::None, Refusal::None, {}, nullptr, 0};
        }
        return KeepFirmware(*firmware, Outcome::Firmware, Refusal::None, frames);
    }

    Setup setup{Outcome::Backend, Refusal::None, {}, nullptr, 0};
    Refusal refusal = Refusal::Device;
    if (backend != nullptr)
    {
        refusal = TryBackend(*backend, wanted, frames, &setup);
        if (refusal == Refusal::None)
        {
            return setup;
        }
    }
    if (firmware == nullptr)
    {
        return {Outcome::None, refusal, {}, nullptr, 0};
    }
    return KeepFirmware(*firmware, Outcome::Fallback, refusal, frames);
}

} // namespace FeatherOS::Display
