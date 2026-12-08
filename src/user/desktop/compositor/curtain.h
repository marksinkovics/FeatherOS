#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_CURTAIN_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_CURTAIN_H

#include "user/desktop/scene/scene.h"
#include "user/graphics/surface.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// What covers the desk while the session is not open (M43 1.2, D3): one opaque node at the bottom
// of the scene layer Lock, the output's size, so that nothing below it reaches the screen. The node
// lives as long as the curtain and is shown or hidden, because a node added later would lie above
// the lock layers added since.
class Curtain
{
public:
    enum class Look : uint8_t
    {
        Wallpaper,
        Dark,
    };

    explicit Curtain(Scene* scene);
    ~Curtain();
    Curtain(const Curtain&) = delete;
    Curtain& operator=(const Curtain&) = delete;

    void SetOutput(int32_t width, int32_t height);
    // Borrowed, the wallpaper the stage draws; null while it is being drawn again. The wallpaper
    // look shows the dark colour (#10151F) until there is one of the output's size.
    void SetWallpaper(const Graphics::Surface* wallpaper);
    void Show(Look look);
    void Hide();

    bool Shown() const;
    Look GetLook() const;
    NodeId Node() const;

private:
    class DarkPainter;

    void Apply();

    Scene* m_scene;
    NodeId m_node;
    DarkPainter* m_painter;
    const Graphics::Surface* m_wallpaper = nullptr;
    int32_t m_width = 0;
    int32_t m_height = 0;
    bool m_shown = false;
    Look m_look = Look::Wallpaper;
};

} // namespace FeatherOS::Desktop

#endif
