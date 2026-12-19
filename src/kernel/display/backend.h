#ifndef FEATHEROS_DISPLAY_BACKEND_H
#define FEATHEROS_DISPLAY_BACKEND_H

#include "kernel/display/screen.h"
#include "kernel/memory/dma.h"

#include <stdint.h>

namespace FeatherOS::Display
{

// Contiguous frames through the direct map, not zeroed.
class FrameSource
{
public:
    virtual bool Allocate(uint64_t bytes, Memory::Dma::Buffer* buffer) = 0;
    virtual void Free(const Memory::Dma::Buffer& buffer) = 0;

protected:
    FrameSource() = default;
    ~FrameSource() = default;
    FrameSource(const FrameSource&) = default;
    FrameSource& operator=(const FrameSource&) = default;
};

enum class Refusal : uint8_t
{
    None,
    Size,
    NoMemory,
    Device,
};

struct Rect
{
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
};

class Backend
{
public:
    virtual const char* Name() const = 0;
    // The bytes of a back buffer for the size, or 0 for one SetMode would refuse (no side effect).
    virtual uint64_t BackBufferBytes(Size size) const = 0;
    // The bytes of the largest back buffer any later SetMode needs, or 0 when the backend does not
    // change modes. Allocated once at boot, so a mode change never needs contiguous memory.
    virtual uint64_t MaxBackBufferBytes() const;
    // Shows a blank screen of exactly that size and describes it. On a refusal the old screen is
    // still shown and *screen is unchanged.
    virtual Refusal SetMode(Size size, Screen* screen) = 0;
    // The sizes SetMode is known to take, best first; a backend that cannot list its modes returns
    // 0.
    virtual uint32_t ModeCount() const;
    virtual bool ModeAt(uint32_t index, Size* size) const;
    // Whether SetMode may be called again after it succeeded.
    virtual bool CanChangeMode() const;
    // Asks the device which size the host window wants now. True, with *size, only when that
    // differs from the last answer and the mode is one SetMode takes. Runs under the display
    // lock, never from panic.
    virtual bool PollPreferredMode(Size* size);
    // Takes the host's current size as the last answer without reporting it, so a window that
    // resized because of our own SetMode is not followed back. Same locking as above.
    virtual void AcceptHostSize();
    // Makes the rectangle of Screen::pixels visible. It runs under the display lock and from
    // panic, so it must not allocate, take a lock or sleep.
    virtual void Present(const Rect& rect);
    // The time one presented frame takes to show; 0 when a present is shown at once.
    virtual uint32_t FramePeriodMicros() const;

protected:
    Backend() = default;
    ~Backend() = default;
    Backend(const Backend&) = default;
    Backend& operator=(const Backend&) = default;
};

} // namespace FeatherOS::Display

#endif
