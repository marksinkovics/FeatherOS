#ifndef FEATHEROS_USER_UI_HOST_H
#define FEATHEROS_USER_UI_HOST_H

#include "../graphics/region.h"
#include "../graphics/surface.h"
#include "event.h"
#include "geometry.h"
#include "pointer_ids.h"
#include "text_input.h"

#include <stdint.h>

namespace FeatherOS::UI
{

// How the toolkit reaches a screen: the host decides when a frame may be drawn.
class SurfaceHost
{
public:
    virtual ~SurfaceHost() = default;

    virtual Size GetSize() const = 0;
    // The pixels of the last ended frame, or unspecified after the size changed. Null while no
    // buffer is free: the host then signals the frame being ready again, as it does after
    // RequestFrame.
    virtual Graphics::Surface* BeginFrame() = 0;
    virtual void EndFrame(const Graphics::Region& damage) = 0;
    virtual void RequestFrame() = 0;
};

// A surface plus what a window needs of its environment: events, the clock, the pointer and the
// title. Popups (OpenPopup) join in A5d.
class Host : public SurfaceHost
{
public:
    // The next event, or false once `deadline_ms` has passed without one.
    virtual bool Wait(uint64_t deadline_ms, HostEvent* event) = 0;
    virtual uint64_t NowMs() = 0;
    virtual void SetPointerShape(PointerId shape) = 0;
    virtual void SetTitle(const char* title) = 0;
    // The focused widget takes typed text from an input method, with this purpose and caret in
    // the surface's coordinates; null when none does. Nothing by default.
    virtual void SetTextInput(const TextInputInfo* info);
};

} // namespace FeatherOS::UI

#endif
