#ifndef FEATHEROS_USER_DESKTOP_CLIENT_LAYER_H
#define FEATHEROS_USER_DESKTOP_CLIENT_LAYER_H

#include "user/desktop/client/window.h"
#include "user/desktop/wire/messages.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// A layer surface (M42 1.3): a Window of the layer role with premultiplied ARGB buffers, whose
// SetLayer goes out before its first buffer. Only a process that holds the Shell role may open
// one; the server ends any other's connection. The surface's size is the buffer's; on an axis
// where the placement names both edges the compositor sends a Configure with the size the output
// leaves, which the program follows with Resize.
class LayerSurface
{
public:
    LayerSurface() = default;
    LayerSurface(const LayerSurface&) = delete;
    LayerSurface& operator=(const LayerSurface&) = delete;

    // The first buffers will be width x height. False for a placement Wire::ValidLayer refuses, or
    // what Window::Create refuses.
    // `format` defaults to premultiplied; the bar passes XRGB.
    bool Open(Connection* connection, uint32_t width, uint32_t height,
              const Wire::SetLayer& placement,
              Graphics::PixelFormat format = Graphics::PixelFormat::PremultipliedArgb);
    // For BeginDraw, EndDraw, RequestFrame, Resize and SetOpaque; null while no layer is open.
    Window* Surface();
    // A new SetLayer, pending until the next commit. With `commit` a commit that attaches nothing
    // follows at once: the layer moves without a new buffer (the dock's slide).
    bool Place(const Wire::SetLayer& placement, bool commit);
    const Wire::SetLayer& Placement() const;
    // Then Open may be called again.
    void Destroy();

private:
    Window m_window;
    Wire::SetLayer m_placement = {};
    bool m_open = false;
};

} // namespace FeatherOS::Desktop

#endif
