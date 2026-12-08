#ifndef FEATHEROS_USER_UI_POPUP_SURFACE_H
#define FEATHEROS_USER_UI_POPUP_SURFACE_H

#include "../graphics/surface.h"
#include "animation.h"
#include "geometry.h"
#include "host.h"
#include "root.h"
#include "tokens.h"
#include "widget.h"

#include <stdint.h>

#include <functional>
#include <memory>
#include <optional>

namespace FeatherOS::UI
{

// What a window keeps of one open popup (design 1.8.2): the host's surface and a root of its own,
// transparent, whose one widget is `content` inset by the shadow's margin. The window draws it in
// its own frames.
//
// It opens with the design's popover motion (1.4): over PopoverMs the picture fades in and rises
// RisePixels, eased, drawn by this class into the host's surface (the buffer's margins hold the
// 3 px; a tooltip has none, so its bottom 3 px are cut until the motion ends). The root is painted
// into a scratch surface and composed at the frame's opacity and offset; the last frame is the
// ordinary one. With reduce motion nothing moves. Closing is at once.
class PopupSurface
{
public:
    static constexpr uint32_t PopoverMs = 80;
    static constexpr int32_t RisePixels = 3;

    // The margin the shadow of `role` needs around a box of `box`: its blur beyond the box, and
    // the offset moved down. All sides are 0 or more.
    static Insets ShadowMargin(ShadowRole role, Size box, int32_t scale = 1000);

    // `size` is the host's surface, margins included; `content` fills what is left of it.
    PopupSurface(std::unique_ptr<SurfaceHost> host, Size size, const Insets& margin,
                 std::optional<ShadowRole> shadow, std::unique_ptr<Widget> content,
                 const Theme& theme, bool reduce_motion, int32_t scale = 1000);
    ~PopupSurface();
    PopupSurface(const PopupSurface&) = delete;
    PopupSurface& operator=(const PopupSurface&) = delete;

    const SurfaceHost& Handle() const;
    Root& GetRoot();
    Widget& Content();
    // Called whenever the root has something to draw.
    void SetPendingListener(std::function<void()> listener);
    // True while damage, a layout or the opening motion waits.
    bool Pending() const;
    // The opening motion has not ended (it ends at the first Draw at or after PopoverMs).
    bool Animating() const;
    // Draws the damage; true when a frame ended. False with none to draw, and also when the host
    // has no buffer, which BeginFrameFailed tells apart.
    bool Draw(uint64_t now_ms);
    bool BeginFrameFailed() const;

private:
    bool Compose(uint64_t now_ms, int32_t progress);

    std::unique_ptr<SurfaceHost> m_host;
    Root m_root;
    bool m_failed;
    bool m_started;
    bool m_animating;
    Animation m_animation;
    int32_t m_progress;
    std::unique_ptr<Graphics::Surface> m_scratch;
};

} // namespace FeatherOS::UI

#endif
