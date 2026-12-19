#ifndef FEATHEROS_USER_GRAPHICS_DISPLAY_BACKEND_H
#define FEATHEROS_USER_GRAPHICS_DISPLAY_BACKEND_H

#include "display.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Graphics
{

// What Display draws and reads through: the console's framebuffer, or a window of the compositor.
// Open and Start are two steps so that Display can make its surface between them, as it always
// did, before the screen is taken.
class DisplayBackend
{
public:
    DisplayBackend() = default;
    DisplayBackend(const DisplayBackend&) = delete;
    DisplayBackend& operator=(const DisplayBackend&) = delete;
    virtual ~DisplayBackend() = default;

    virtual Status Open(int32_t* width, int32_t* height, uint32_t* console) = 0;
    virtual Status Start(uint32_t acquire_flags) = 0;
    // Gives the screen back; closes what Open opened even when Start was not reached.
    virtual void Close() = 0;
    // Copies the rectangles of `screen`, which are inside it. Stops at the first failure.
    virtual Status Present(const Surface& screen, const Rectangle* areas, size_t count) = 0;
    virtual Status WaitEvent(int32_t timeout_ms, Event* event) = 0;
    virtual Status DroppedEvents(uint32_t* count) = 0;
    // The screen's current size, after a Resized event. A backend that never emits one keeps the
    // default.
    virtual Status Query(int32_t* width, int32_t* height);
    virtual Status ListModes(Modes* modes);
    virtual Status SetMode(int32_t width, int32_t height);
    virtual int Descriptor() const = 0;
    // The errno of the last failure.
    virtual int Error() const = 0;
};

// The backend of a program that wants a window when it was not started on a console. The
// factory returns null when it cannot even try; a backend whose Open fails is dropped and the
// framebuffer is tried. Nothing is registered by default, so a program that does not link a
// factory always uses the framebuffer.
using WindowBackendFactory = DisplayBackend* (*)();
void SetWindowBackendFactory(WindowBackendFactory factory);

} // namespace FeatherOS::Graphics

#endif
