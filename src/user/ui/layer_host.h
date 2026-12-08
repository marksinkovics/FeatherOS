#ifndef FEATHEROS_USER_UI_LAYER_HOST_H
#define FEATHEROS_USER_UI_LAYER_HOST_H

#include "window_host.h"

#include "user/desktop/client/layer.h"
#include "user/desktop/wire/messages.h"

namespace FeatherOS::UI
{

// A WindowHost over a layer surface of the shell (M42 1.3, 1.10): premultiplied ARGB buffers of
// `size`, placed by a SetLayer that goes out before the first one. The compositor sends a layer
// no first Configure, so Open does not wait for one; one that comes later (the output changed
// under a layer that spans an axis) is handled as a window's. A layer has no title, which
// SetTitle leaves unsent.
//
// Only the process that holds the Shell role may open one: the compositor ends any other's
// connection.
class LayerHost final : public WindowHost
{
public:
    explicit LayerHost(ConnectionHub& hub);
    ~LayerHost() override;

    // False for a placement Wire::ValidLayer refuses, a size the library refuses, or a
    // connection that has ended.
    bool Open(const Desktop::Wire::SetLayer& placement, Size size,
              Graphics::PixelFormat format = Graphics::PixelFormat::PremultipliedArgb);
    // A new placement, pending until the next commit; with `commit` a commit with no buffer goes
    // out at once, so the layer moves without being drawn again.
    bool Place(const Desktop::Wire::SetLayer& placement, bool commit = false);
    const Desktop::Wire::SetLayer& Placement() const;
    // A new buffer size with a placement that fits it, taking effect at the next frame; the
    // caller tells the Window with Resized(). False for a size the library refuses.
    bool Resize(Size size, const Desktop::Wire::SetLayer& placement);
    // Gives or returns the keyboard of a layer whose placement says keyboard 1.
    bool SetShellFocus(bool focus);

    void SetTitle(const char* title) override;

private:
    Desktop::LayerSurface m_layer;
};

} // namespace FeatherOS::UI

#endif
