#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_FRAME_MENU_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_FRAME_MENU_H

#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/menu.h"
#include "user/graphics/region.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <vector>

// The window menu as one painted scene node in the Top layer (design M40 1.7, D13): M41 1.6's
// `Menu` row drawn by the compositor itself, from the model's rows and selection. `guirender` and
// the tests draw the same.
namespace FeatherOS::Desktop
{

// Everything the painter draws from.
struct MenuLook
{
    std::vector<Wm::MenuItem> items;
    int selected = -1;
    int32_t scroll = 0;
    // The box: its width and what shows of its height.
    Wm::Size box{0, 0};
    // The interface scale, in thousandths.
    int32_t scale = 1000;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);

    bool SameAs(const MenuLook& other) const;
};

// The box's width: the widest row plus the padding and the border, at least 190.
int32_t MenuWidth(const std::vector<Wm::MenuItem>& items, int32_t scale = 1000);

// The look of an open menu `width` wide; the box's height is what shows of it.
MenuLook MakeMenuLook(const Wm::Menu& menu, int32_t width, const UI::Theme& theme);

// All relative to the box's top-left. The node reaches as far as the shadow does (the box itself
// when the theme has none).
Graphics::Rectangle MenuNodeRectangle(const MenuLook& look);
// The box less its four rounded corners, which blend over the shadow.
Graphics::Region MenuOpaque(const MenuLook& look);

class MenuPainter : public NodePainter
{
public:
    explicit MenuPainter(const MenuLook& look);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    const MenuLook& m_look;
};

// Holds the look and the painter the scene borrows, so it must outlive the node's use of them and
// must not move.
class FrameMenu
{
public:
    FrameMenu();
    FrameMenu(const FrameMenu&) = delete;
    FrameMenu& operator=(const FrameMenu&) = delete;

    const MenuLook& Look() const;
    // Shows the box with its top-left at (x, y); a look that differs from the last damages the
    // node whole.
    void Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const MenuLook& look);
    void Hide(Scene& scene, NodeId node);

private:
    MenuLook m_look;
    MenuPainter m_painter;
    bool m_applied = false;
};

} // namespace FeatherOS::Desktop

#endif
