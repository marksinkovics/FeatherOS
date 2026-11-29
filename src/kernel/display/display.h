#ifndef FEATHEROS_DISPLAY_DISPLAY_H
#define FEATHEROS_DISPLAY_DISPLAY_H

#include "kernel/display/backend.h"
#include "kernel/display/screen.h"

#include <stddef.h>
#include <stdint.h>

struct limine_framebuffer;

namespace FeatherOS::Display
{

// Fills *screen from the bootloader's framebuffer; false for a mode the kernel cannot draw on.
bool FromBootloader(const limine_framebuffer* framebuffer, Screen* screen);

enum class Outcome : uint8_t
{
    // The firmware's screen, with nothing to change.
    Firmware,
    // The backend's screen, now shown.
    Backend,
    // The firmware's screen, because the backend could not give the wanted size (see refusal).
    Fallback,
    // Nothing to draw on: serial only.
    None,
};

struct Setup
{
    Outcome outcome;
    Refusal refusal;
    Screen screen;
    uint8_t* back_buffer;
    size_t capacity;
};

// A size is wanted (both sides non-zero) and the firmware's screen is not it, or there is none.
bool WantsBackend(const Screen* firmware, Size wanted);

// Chooses the screen and allocates its back buffer from frames. firmware is null without a usable
// firmware framebuffer and backend without one. The back buffer exists before SetMode runs and is
// freed again on a refusal, so the firmware's screen stays as it was. outcome is None when there
// is nothing to draw on (refusal then says why, NoMemory for a failed back buffer).
Setup Open(const Screen* firmware, Size wanted, Backend* backend, FrameSource& frames);

} // namespace FeatherOS::Display

#endif
