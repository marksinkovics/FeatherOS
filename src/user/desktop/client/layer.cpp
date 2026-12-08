#include "user/desktop/client/layer.h"

namespace FeatherOS::Desktop
{

bool LayerSurface::Open(Connection* connection, uint32_t width, uint32_t height,
                        const Wire::SetLayer& placement, Graphics::PixelFormat format)
{
    if (m_open || !Wire::ValidLayer(placement))
    {
        return false;
    }
    if (!m_window.Create(connection, width, height, format, Wire::RoleLayer))
    {
        return false;
    }
    m_open = true;
    m_placement = placement;
    if (!m_window.SetLayer(placement))
    {
        Destroy();
        return false;
    }
    return true;
}

Window* LayerSurface::Surface()
{
    return m_open ? &m_window : nullptr;
}

bool LayerSurface::Place(const Wire::SetLayer& placement, bool commit)
{
    if (!m_open || !Wire::ValidLayer(placement) || !m_window.SetLayer(placement))
    {
        return false;
    }
    m_placement = placement;
    return !commit || m_window.CommitNow();
}

const Wire::SetLayer& LayerSurface::Placement() const
{
    return m_placement;
}

void LayerSurface::Destroy()
{
    m_window.Destroy();
    m_open = false;
}

} // namespace FeatherOS::Desktop
