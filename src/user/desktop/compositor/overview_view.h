#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_OVERVIEW_VIEW_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_OVERVIEW_VIEW_H

#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/overview.h"
#include "user/graphics/color.h"
#include "user/graphics/region.h"
#include "user/ui/art.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <string>
#include <vector>

// The overview as one painted scene node in the Top layer (design M40 1.8, D14): the prototype's
// `#overview` drawn by the compositor itself from the model's places, the windows' thumbnails and
// their names. `guirender` and the tests draw the same.
namespace FeatherOS::Desktop
{

// What the view needs to know of a window of the grid that the model does not.
struct OverviewEntry
{
    uint32_t window = 0;
    bool minimized = false;
    // The label: the window's title, or its app_id when it has none.
    std::string name;
    std::string app;
};

// A window of a workspace's mini: its frame in the output (bottom to top, minimized ones left
// out) and its app.
struct OverviewSpaceWindow
{
    Wm::Rectangle frame{0, 0, 0, 0};
    std::string app;
};

struct OverviewMiniWindow
{
    // In the mini's padding box.
    Graphics::Rectangle rectangle{0, 0, 0, 0};
    Graphics::Color color = 0;
};

struct OverviewMiniLook
{
    Wm::OverviewColumn column;
    bool current = false;
    // The pointer is on it, the keyboard is on it, a dragged thumbnail is over it.
    bool hover = false;
    bool focused = false;
    bool drop = false;
    // The × shows while the pointer or the keyboard is on a mini and another workspace is left.
    bool remove = false;
    bool remove_hover = false;
    std::string name;
    std::vector<OverviewMiniWindow> windows;
};

struct OverviewItemLook
{
    uint32_t window = 0;
    bool minimized = false;
    std::string name;
    UI::AppTile tile;
    Wm::OverviewItemPlace place;
    // The pointer or the keyboard is on it: the border, and the ×.
    bool active = false;
    bool close_hover = false;
    // It is being dragged: its thumbnail is the ghost's.
    bool dragged = false;
};

// The dragged thumbnail, centred on the pointer.
struct OverviewGhost
{
    uint32_t window = 0;
    bool minimized = false;
    UI::AppTile tile;
    Graphics::Rectangle place{0, 0, 0, 0};
};

// Everything the painter draws from but the thumbnails' pictures, which it asks `thumbnails` for
// when it paints (a finished one changes without the look changing).
struct OverviewLook
{
    // The interface scale, in thousandths.
    int32_t scale = 1000;
    Wm::Size panel{0, 0};
    Graphics::Rectangle strip{0, 0, 0, 0};
    Graphics::Rectangle main{0, 0, 0, 0};
    Graphics::Rectangle hint{0, 0, 0, 0};
    std::vector<OverviewMiniLook> minis;
    std::vector<OverviewItemLook> items;
    bool has_ghost = false;
    OverviewGhost ghost;
    // "Workspace N has no windows" while the grid is empty.
    std::string empty;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    const Thumbnails* thumbnails = nullptr;

    bool SameAs(const OverviewLook& other) const;
};

// The hint row's text.
const char* OverviewHint();

// The width of "Add", which the strip's layout needs.
int32_t OverviewAddLabelWidth(int32_t scale = 1000);

// What the model's layout takes for each entry: its thumbnail's size (the box's, for a window that
// has no thumbnail) and its label's width.
std::vector<Wm::OverviewItemSize> OverviewSizes(const std::vector<OverviewEntry>& entries,
                                                const Thumbnails& thumbnails, Wm::Size box,
                                                int32_t scale = 1000);

// The look of a placed overview. `entries` are the model's windows in order; `spaces[n]` holds
// workspace n + 1's windows for its mini.
OverviewLook MakeOverviewLook(const Wm::Overview& overview,
                              const std::vector<OverviewEntry>& entries,
                              const std::vector<std::vector<OverviewSpaceWindow>>& spaces,
                              const UI::Theme& theme, const Thumbnails* thumbnails);

// The panel's own coordinates, from (0, 0).
Graphics::Rectangle OverviewNodeRectangle(const OverviewLook& look);

class OverviewPainter : public NodePainter
{
public:
    explicit OverviewPainter(const OverviewLook& look);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    const OverviewLook& m_look;
};

// Holds the look and the painter the scene borrows, so it must outlive the node's use of them and
// must not move.
class OverviewView
{
public:
    OverviewView();
    OverviewView(const OverviewView&) = delete;
    OverviewView& operator=(const OverviewView&) = delete;

    const OverviewLook& Look() const;
    // Shows the panel with its top-left at (x, y); a look that differs from the last damages the
    // node whole and is reported.
    bool Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const OverviewLook& look);
    // A picture it shows changed.
    void Invalidate(Scene& scene, NodeId node);
    void Hide(Scene& scene, NodeId node);

private:
    OverviewLook m_look;
    OverviewPainter m_painter;
    bool m_applied = false;
};

} // namespace FeatherOS::Desktop

#endif
