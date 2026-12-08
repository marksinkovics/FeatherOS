#include "user/desktop/client/popup.h"

namespace FeatherOS::Desktop
{

bool Popup::Open(Window& parent, const PopupPlacement& placement, uint32_t width, uint32_t height,
                 PopupKind kind)
{
    const uint32_t role = static_cast<uint32_t>(kind);
    // A popup belongs to a window or a layer of the shell; a tooltip also to an open popup.
    const bool parent_fits = parent.Role() == Wire::RoleWindow ||
                             parent.Role() == Wire::RoleLayer ||
                             (kind == PopupKind::Tooltip && parent.Role() == Wire::RolePopup);
    // The server refuses a parent it has not mapped and ends the connection, so a program's slip
    // stops here: nothing was committed (or the size just changed and nothing yet of the new one).
    if (m_open || !parent.Valid() || !parent_fits || parent.m_newest == nullptr)
    {
        return false;
    }
    if (!m_window.Create(parent.m_connection, width, height,
                         Graphics::PixelFormat::PremultipliedArgb, role))
    {
        return false;
    }
    m_open = true;
    Wire::PlacePopup request = {};
    request.parent = parent.Number();
    request.anchor_x = placement.anchor.x;
    request.anchor_y = placement.anchor.y;
    request.anchor_width = placement.anchor.width;
    request.anchor_height = placement.anchor.height;
    request.side = static_cast<uint32_t>(placement.side);
    request.margin_left = placement.margin.left;
    request.margin_top = placement.margin.top;
    request.margin_right = placement.margin.right;
    request.margin_bottom = placement.margin.bottom;
    if (!m_window.PlacePopup(request))
    {
        Destroy();
        return false;
    }
    return true;
}

Window* Popup::Surface()
{
    return m_open ? &m_window : nullptr;
}

bool Popup::Done() const
{
    return m_open && m_window.Ended();
}

void Popup::Destroy()
{
    m_window.Destroy();
    m_open = false;
}

} // namespace FeatherOS::Desktop
