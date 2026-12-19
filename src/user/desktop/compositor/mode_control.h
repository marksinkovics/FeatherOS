#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_MODE_CONTROL_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_MODE_CONTROL_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop
{

// What the compositor needs of the display to change its resolution; the kernel's FB_GET_MODES and
// FB_SET_MODE sit behind it (compositor.cpp), a fake behind it in the tests.
class ModeControl
{
public:
    ModeControl() = default;
    ModeControl(const ModeControl&) = delete;
    ModeControl& operator=(const ModeControl&) = delete;
    virtual ~ModeControl() = default;

    // Up to `capacity` modes, best first; the count.
    virtual size_t Modes(Wire::ModeEntry* out, size_t capacity) = 0;
    // False for a display with one mode that cannot change (ramfb, a firmware framebuffer).
    virtual bool Changeable() = 0;
    virtual Wire::ModeEntry Current() = 0;
    // False leaves the screen as it was.
    virtual bool Apply(uint32_t width, uint32_t height) = 0;
};

} // namespace FeatherOS::Desktop

#endif
