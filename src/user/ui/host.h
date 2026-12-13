#ifndef FEATHEROS_USER_UI_HOST_H
#define FEATHEROS_USER_UI_HOST_H

#include "../graphics/region.h"
#include "../graphics/surface.h"
#include "event.h"
#include "geometry.h"
#include "pointer_ids.h"
#include "text_input.h"

#include "user/desktop/placement.h"

#include <stdint.h>

#include <memory>

namespace FeatherOS::UI
{

// Where a popup goes: the anchor is in the window's pixels, the margin is the shadow's, part of
// the popup's buffer but not of the box that PlacePopup (desktop/placement.h) places.
using PopupSide = Desktop::PopupSide;

enum class PopupKind : uint8_t
{
    // A menu: it takes the pointer and ends at a press elsewhere.
    Popup,
    // Never takes input.
    Tooltip,
};

struct PopupPlacement
{
    Rectangle anchor;
    PopupSide side;
    Insets margin;
    // The open popup the anchor is in (a child menu's), in its buffer's pixels; null for the
    // window.
    const class SurfaceHost* parent = nullptr;
};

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

// A surface plus what a window needs of its environment: events, the clock, the pointer, the
// title and popups.
class Host : public SurfaceHost
{
public:
    // The next event, or false once `deadline_ms` has passed without one.
    virtual bool Wait(uint64_t deadline_ms, HostEvent* event) = 0;
    virtual uint64_t NowMs() = 0;
    virtual void SetPointerShape(PointerId shape) = 0;
    // Drag and drop, for hosts on the desktop. False when the drag could not be asked for; a
    // DragEnd event follows a true one.
    virtual bool StartDrag(const DragData& data)
    {
        (void)data;
        return false;
    }
    virtual void AcceptDrag(uint32_t drag, uint32_t action)
    {
        (void)drag;
        (void)action;
    }
    // The file types a confined app takes in a drop (drag-and-drop.md 9, G3).
    virtual void SetDropTypes(const std::string& extensions)
    {
        (void)extensions;
    }
    virtual void SetTitle(const char* title) = 0;
    // A popup surface of `size` (the buffer's, margins included) placed beside the window's
    // anchor; its pointer events and its PopupDone name the returned host. Null when the host
    // cannot make one. Destroying the returned host closes the popup.
    virtual std::unique_ptr<SurfaceHost> OpenPopup(const PopupPlacement& placement, Size size,
                                                   PopupKind kind) = 0;
    // The screen the popups are placed in, in the window's pixels; 0x0 when unknown.
    virtual Size OutputSize() const = 0;
    // The interface scale in thousandths, fixed for the host's life.
    virtual int32_t Scale() const;
    // The focused widget takes typed text from an input method, with this purpose and caret in
    // the surface's coordinates; null when none does. Nothing by default.
    virtual void SetTextInput(const TextInputInfo* info);
};

} // namespace FeatherOS::UI

#endif
