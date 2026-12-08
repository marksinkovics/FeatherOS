#include "layer_host.h"

namespace FeatherOS::UI
{

LayerHost::LayerHost(ConnectionHub& hub) : WindowHost(hub) {}

LayerHost::~LayerHost()
{
    // The base would destroy the surface after m_layer is gone.
    Release();
    m_layer.Destroy();
}

bool LayerHost::Open(const Desktop::Wire::SetLayer& placement, Size size,
                     Graphics::PixelFormat format)
{
    if (size.width <= 0 || size.height <= 0 || m_layer.Surface() != nullptr ||
        !m_layer.Open(&GetConnection(), static_cast<uint32_t>(size.width),
                      static_cast<uint32_t>(size.height), placement, format))
    {
        return false;
    }
    SetSurface(m_layer.Surface());
    return true;
}

bool LayerHost::Place(const Desktop::Wire::SetLayer& placement, bool commit)
{
    return m_layer.Place(placement, commit);
}

const Desktop::Wire::SetLayer& LayerHost::Placement() const
{
    return m_layer.Placement();
}

bool LayerHost::Resize(Size size, const Desktop::Wire::SetLayer& placement)
{
    Desktop::Window* surface = m_layer.Surface();
    if (surface == nullptr || size.width <= 0 || size.height <= 0 ||
        !m_layer.Place(placement, false))
    {
        return false;
    }
    return surface->Resize(static_cast<uint32_t>(size.width), static_cast<uint32_t>(size.height));
}

bool LayerHost::SetShellFocus(bool focus)
{
    Desktop::Window* surface = m_layer.Surface();
    return surface != nullptr && surface->SetShellFocus(focus);
}

void LayerHost::SetTitle(const char*) {}

} // namespace FeatherOS::UI
