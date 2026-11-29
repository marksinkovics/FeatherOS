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

class Backend
{
public:
    virtual const char* Name() const = 0;
    // The bytes of a back buffer for the size, or 0 for one SetMode would refuse (no side effect).
    virtual uint64_t BackBufferBytes(Size size) const = 0;
    // Shows a blank screen of exactly that size and describes it. On a refusal the old screen is
    // still shown and *screen is unchanged.
    virtual Refusal SetMode(Size size, Screen* screen) = 0;

protected:
    Backend() = default;
    ~Backend() = default;
    Backend(const Backend&) = default;
    Backend& operator=(const Backend&) = default;
};

} // namespace FeatherOS::Display

#endif
