#include "user/desktop/wire/messages.h"

#include "user/graphics/region.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

bool WithinOutput(int32_t value)
{
    return value >= -Graphics::Region::Limit && value <= Graphics::Region::Limit;
}

bool Side(uint32_t value, uint32_t most)
{
    return value >= 1 && value <= most;
}

} // namespace

bool ValidCaptureStatus(uint32_t status)
{
    return status >= CaptureDone && status <= CaptureRate;
}

bool ValidCapture(const Capture& capture)
{
    if (capture.kind < CaptureScreen || capture.kind > CaptureRectangle)
    {
        return false;
    }
    const uint32_t known = capture.kind == CaptureWindow ? CaptureNoShadow : 0;
    if ((capture.flags & ~known) != 0 || (capture.kind != CaptureWindow && capture.window != 0))
    {
        return false;
    }
    if (capture.kind != CaptureRectangle)
    {
        return capture.x == 0 && capture.y == 0 && capture.width == 0 && capture.height == 0;
    }
    // A negative side turns into one above any limit.
    return WithinOutput(capture.x) && WithinOutput(capture.y) &&
           Side(static_cast<uint32_t>(capture.width), MaxBufferSide) &&
           Side(static_cast<uint32_t>(capture.height), MaxBufferSide);
}

bool ValidCaptured(const Captured& captured)
{
    if (!ValidCaptureStatus(captured.status) || (captured.flags & ~CapturedOpaque) != 0)
    {
        return false;
    }
    if (captured.status == CaptureDone)
    {
        return WithinOutput(captured.x) && WithinOutput(captured.y) &&
               Side(captured.width, MaxBufferSide) && Side(captured.height, MaxBufferSide);
    }
    if (captured.x != 0 || captured.y != 0 || captured.flags != 0)
    {
        return false;
    }
    if (captured.status == CaptureTooSmall)
    {
        return Side(captured.width, MaxCaptureNeeded) && Side(captured.height, MaxCaptureNeeded);
    }
    return captured.width == 0 && captured.height == 0;
}

} // namespace FeatherOS::Desktop::Wire
