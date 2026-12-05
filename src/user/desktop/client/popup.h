#ifndef FEATHEROS_USER_DESKTOP_CLIENT_POPUP_H
#define FEATHEROS_USER_DESKTOP_CLIENT_POPUP_H

#include "user/desktop/client/window.h"
#include "user/desktop/placement.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/dirty_region.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

enum class PopupKind : uint32_t
{
    Popup = Wire::RolePopup,
    Tooltip = Wire::RoleTooltip,
};

// The anchor is in the parent's pixels; the margin is the shadow's, part of the buffer.
struct PopupPlacement
{
    Graphics::Rectangle anchor;
    PopupSide side;
    PopupMargin margin;
};

// A popup or tooltip surface (M41 1.8.1): a Window made with its role and ARGB buffers, placed
// before its first commit. The server gives it no Configure, so its commits carry serial 0; it
// opens only while its parent has the keyboard focus, else PopupDone follows the first commit.
// After PopupDone (Listener::OnPopupDone) the window is ended: every request returns false and
// BeginDraw gives null until Destroy, since the server ignores them.
class Popup
{
public:
    Popup() = default;
    Popup(const Popup&) = delete;
    Popup& operator=(const Popup&) = delete;

    // The size is the buffer's, margins included. The parent is a Window, or for a tooltip an open
    // popup's Surface(). False when the parent has no committed buffer (also between a Resize's
    // BeginDraw and its commit), when a popup is already open, also an ended one not yet
    // destroyed, and for a parent that is not allowed (a popup's parent is a window or a layer of
    // the shell, a tooltip's also an open popup). A parent the program itself unmapped with an
    // empty Attach is not known to the library, and the server ends the connection for it.
    bool Open(Window& parent, const PopupPlacement& placement, uint32_t width, uint32_t height,
              PopupKind kind);
    // The window for BeginDraw, EndDraw, RequestFrame, Resize, SetOpaque and SetPointer; null
    // while no popup is open.
    Window* Surface();
    // PopupDone has come and the popup is not yet destroyed.
    bool Done() const;
    // Then Open may be called again.
    void Destroy();

private:
    Window m_window;
    bool m_open = false;
};

} // namespace FeatherOS::Desktop

#endif
