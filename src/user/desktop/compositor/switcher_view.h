#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SWITCHER_VIEW_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SWITCHER_VIEW_H

#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/switcher.h"
#include "user/graphics/color.h"
#include "user/graphics/region.h"
#include "user/ui/art.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <string>
#include <vector>

// The switcher as one painted scene node in the Top layer (design M40 1.8, D14): the prototype's
// `.swbox` drawn by the compositor itself from the model's places, the windows' thumbnails and
// their names. `guirender` and the tests draw the same.
namespace FeatherOS::Desktop
{

// What the view needs to know of a window that the model does not.
struct SwitcherEntry
{
    uint32_t window = 0;
    bool minimized = false;
    // The label: the window's title, or its app_id when it has none.
    std::string name;
    std::string app;
};

struct SwitcherItemLook
{
    uint32_t window = 0;
    bool minimized = false;
    std::string name;
    UI::AppTile tile;
    Wm::SwitcherItemPlace place;
};

// Everything the painter draws from but the thumbnails' pictures, which it asks `thumbnails` for
// when it paints (a finished one changes without the look changing).
struct SwitcherLook
{
    std::vector<SwitcherItemLook> items;
    int selected = -1;
    // The box.
    Wm::Size box{0, 0};
    // The interface scale, in thousandths.
    int32_t scale = 1000;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    const Thumbnails* thumbnails = nullptr;

    bool SameAs(const SwitcherLook& other) const;
};

// The width of a label: the tile, and the name after a gap of 6, at most 180 together.
int32_t SwitcherLabelWidth(const std::string& name, int32_t scale = 1000);

// What the model's layout takes for each entry: its thumbnail's size (the box's, for a window that
// has no thumbnail) and its label's width.
std::vector<Wm::SwitcherItemSize> SwitcherSizes(const std::vector<SwitcherEntry>& entries,
                                                const Thumbnails& thumbnails, int32_t scale = 1000);

// The look of a placed switcher; `entries` are the model's windows in order.
SwitcherLook MakeSwitcherLook(const Wm::Switcher& switcher,
                              const std::vector<SwitcherEntry>& entries, const UI::Theme& theme,
                              const Thumbnails* thumbnails);

// A window's thumbnail at `area`: its finished picture with rounded corners, half faded when the
// window is minimized, else `desk` (and the app's tile when it has none admitted). The overview
// draws the same.
void PaintThumbnail(Graphics::Canvas& canvas, const Thumbnails* thumbnails, uint32_t window,
                    bool minimized, const Graphics::Rectangle& area, const UI::AppTile& tile,
                    const UI::Theme& theme, int32_t scale = 1000);
// An item's label: the app's tile at the left of `label` and the name after it, ending in an
// ellipsis when it does not fit.
void PaintAppLabel(Graphics::Canvas& canvas, const Graphics::Rectangle& label,
                   const UI::AppTile& tile, const std::string& name, Graphics::Color text,
                   int32_t scale = 1000);

// All relative to the box's top-left. The node reaches as far as the shadow does.
Graphics::Rectangle SwitcherNodeRectangle(const SwitcherLook& look);
// The box less its four rounded corners, which blend over the shadow.
Graphics::Region SwitcherOpaque(const SwitcherLook& look);

class SwitcherPainter : public NodePainter
{
public:
    explicit SwitcherPainter(const SwitcherLook& look);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    const SwitcherLook& m_look;
};

// Holds the look and the painter the scene borrows, so it must outlive the node's use of them and
// must not move.
class SwitcherView
{
public:
    SwitcherView();
    SwitcherView(const SwitcherView&) = delete;
    SwitcherView& operator=(const SwitcherView&) = delete;

    const SwitcherLook& Look() const;
    // Shows the box with its top-left at (x, y); a look that differs from the last damages the
    // node whole and is reported.
    bool Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const SwitcherLook& look);
    // A picture it shows changed.
    void Invalidate(Scene& scene, NodeId node);
    void Hide(Scene& scene, NodeId node);

private:
    SwitcherLook m_look;
    SwitcherPainter m_painter;
    bool m_applied = false;
};

} // namespace FeatherOS::Desktop

#endif
