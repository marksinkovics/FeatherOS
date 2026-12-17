#ifndef FEATHEROS_USER_DESKTOP_WM_OVERVIEW_H
#define FEATHEROS_USER_DESKTOP_WM_OVERVIEW_H

#include "user/desktop/wm/geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

// The workspace overview's model (design M40 1.8, D14, I14): the strip of workspaces over the grid
// of the current workspace's windows, laid out from the prototype's `drawOverview` and its CSS.
// Pure: no fonts (a label's width is the view's), no scene, no clock. Coordinates are the panel's:
// its origin is the panel's top-left, which lies `top` pixels down the output. What a click or a
// key does is the compositor's (A7b).
namespace FeatherOS::Desktop::Wm
{

// `.ovstrip`: padding 14 12 8, gap 12.
constexpr int32_t OverviewStripTop = 14;
constexpr int32_t OverviewStripSide = 12;
constexpr int32_t OverviewStripBottom = 8;
constexpr int32_t OverviewStripGap = 12;
// `.ovmini`: 150 wide, a 2 px border; its label 5 px below, one line of 16.
constexpr int32_t OverviewMiniWidth = 150;
constexpr int32_t OverviewMiniBorder = 2;
constexpr int32_t OverviewMiniGap = 5;
constexpr int32_t OverviewMiniLabelHeight = 16;
// "Add" is 0.8 of a mini's height wide, in per mille.
constexpr int32_t OverviewAddPerMille = 800;
// `.ovhint`: a line of 16 and 10 below it.
constexpr int32_t OverviewHintHeight = 26;
// `.ovmain`: padding 16, gap 16.
constexpr int32_t OverviewMainPadding = 16;
constexpr int32_t OverviewGridGap = 16;
// `.ovwin`: padding 6, a 2 px border, a gap of 6 between thumbnail and label, a label of 18. The
// grid reserves 46 of height and 16 of width for them (the padding, the border and the label).
constexpr int32_t OverviewItemBorder = 2;
constexpr int32_t OverviewItemPadding = 6;
constexpr int32_t OverviewItemInset = OverviewItemBorder + OverviewItemPadding;
constexpr int32_t OverviewItemGap = 6;
constexpr int32_t OverviewLabelHeight = 18;
constexpr int32_t OverviewItemExtraWidth = 16;
constexpr int32_t OverviewItemExtraHeight = 46;
constexpr int32_t OverviewMinimumThumbWidth = 80;
constexpr int32_t OverviewMinimumThumbHeight = 60;
// `.swn`: a label is at most 180 wide, and at most as wide as the thumbnail box.
constexpr int32_t OverviewLabelMaximum = 180;
// `.ovx`: a round 22 px button 6 px beyond the item's top-right padding corner.
constexpr int32_t OverviewCloseSize = 22;
constexpr int32_t OverviewCloseOverhang = 6;
// A press on an item becomes a drag at this distance (the prototype's 5 px); the thumbnail then
// follows the pointer at 60 percent and opacity 217.
constexpr int32_t OverviewDragDistance = 5;
constexpr int32_t OverviewDragPercent = 60;
constexpr uint8_t OverviewDragOpacity = 217;
// What a wheel notch scrolls.
constexpr int32_t OverviewWheelStep = 48;

struct OverviewConfig
{
    Size output{0, 0};
    // The reserved top: the panel starts there.
    int32_t top = 0;
    uint32_t workspaces = 1;
    uint32_t current = 1;
    // The width of "Add", which widens its column when it is wider than the mini.
    int32_t add_label_width = 0;
    // The interface scale in thousandths (D35); the constants above are design pixels.
    int32_t scale = 1000;
};

// One column of the strip: a workspace's mini and its label, or Add (workspace 0).
struct OverviewColumn
{
    uint32_t workspace = 0;
    Rectangle mini{0, 0, 0, 0};
    Rectangle label{0, 0, 0, 0};
};

// Everything that does not depend on the windows' thumbnails.
struct OverviewPlan
{
    // In the output.
    Rectangle panel{0, 0, 0, 0};
    // In the panel.
    Rectangle strip{0, 0, 0, 0};
    Rectangle main{0, 0, 0, 0};
    Rectangle hint{0, 0, 0, 0};
    int32_t mini_height = 0;
    std::vector<OverviewColumn> columns;
    // The columns and gaps together, without the strip's padding.
    int32_t strip_content = 0;
    // The grid for the windows counted: its columns and rows, the thumbnail box, and the main
    // area's size less its padding.
    int grid_columns = 0;
    int grid_rows = 0;
    Size box{0, 0};
    int32_t area_width = 0;
    int32_t area_height = 0;
    int32_t scale = 1000;

    // The strip's offset that keeps the columns reachable: 0 up to this.
    int32_t MaximumStripScroll() const;
};

// `windows` is how many windows the grid is for; the grid's numbers are those of design 1.8:
// `cols` the smallest c with c * c * mh * W >= n * mw * H (at most n), `tw` and `th` from the
// space left after the gaps and the 16 and 46 each item reserves, at least 80 and 60.
OverviewPlan PlanOverview(const OverviewConfig& config, size_t windows, int32_t strip_scroll);

// What the layout needs of one item: the size its thumbnail is drawn at, and the label's width
// (the tile, its gap and the name, cut to the box and to OverviewLabelMaximum).
struct OverviewItemSize
{
    Size thumbnail{0, 0};
    int32_t label_width = 0;
};

// Where the parts of an item are, in the panel's coordinates with the scroll applied: the item
// (the grid cell, as tall as its row), the ring around the thumbnail and the label only (the
// hover and focus ring, the pointer's target and the close button's anchor), then the thumbnail
// and the label inside them.
struct OverviewItemPlace
{
    Rectangle item{0, 0, 0, 0};
    Rectangle ring{0, 0, 0, 0};
    Rectangle thumbnail{0, 0, 0, 0};
    Rectangle label{0, 0, 0, 0};
};

enum class OverviewKind : uint8_t
{
    None,
    // A workspace's mini; `id` is its number.
    Space,
    Add,
    // An item of the grid; `id` is the window.
    Window,
    // The × of an item, which hover and the pointer know of, the keyboard does not.
    Close,
    // The × of a workspace's mini (more than one workspace left); `id` is its number. The
    // keyboard removes the focused mini with Delete.
    Remove,
};

struct OverviewTarget
{
    OverviewKind kind = OverviewKind::None;
    uint32_t id = 0;

    bool operator==(const OverviewTarget& other) const
    {
        return kind == other.kind && id == other.id;
    }
};

// The × of an item, in the item's coordinates: it overhangs the padding box's top-right corner.
Rectangle OverviewClosePlace(const Rectangle& item, int32_t scale = 1000);

class Overview
{
public:
    void Open();
    void Close();
    bool IsOpen() const;

    // The output, the workspaces and the windows of the current workspace (in the order the grid
    // shows them) the layout is for. A new list or configuration drops a layout made for another.
    void Configure(const OverviewConfig& config);
    void SetWindows(const std::vector<uint32_t>& windows);
    const OverviewConfig& Config() const;
    const std::vector<uint32_t>& Windows() const;
    bool Contains(uint32_t window) const;

    // The plan for the configuration and the windows; empty before Configure.
    const OverviewPlan& Plan() const;
    // The thumbnail box each window is asked for.
    Size ThumbnailBox() const;

    // Lays the items out (one size for each window, in order) and cuts the scrolls to what the
    // layout allows. Items wrap as a flex row does, rows and block centred in the main area, or
    // from its top when the block does not fit: nothing goes under the strip or the hint.
    void Place(const std::vector<OverviewItemSize>& sizes);
    bool Placed() const;
    OverviewItemPlace ItemPlace(size_t index) const;
    size_t ItemCount() const;
    // The item at a point of the panel; -1 outside every item and outside the main area.
    int ItemAt(int32_t x, int32_t y) const;
    // The strip's column at a point; -1 for none.
    int ColumnAt(int32_t x, int32_t y) const;
    // What is under a point of the panel: a mini or Add, a × (round, and inside the main area), an
    // item, else nothing.
    OverviewTarget TargetAt(int32_t x, int32_t y) const;

    // The pointer's target and the keyboard's. Both are dropped when what they name is gone (a
    // window that left, a workspace beyond the count); the keyboard's window is replaced by the
    // one that takes its place in the grid, so that Delete can go on. Tab goes over the minis, Add
    // and the items; from nothing it starts at the first (the last backwards).
    const OverviewTarget& Hover() const;
    void SetHover(const OverviewTarget& target);
    const OverviewTarget& Focus() const;
    void SetFocus(const OverviewTarget& target);
    void StepFocus(bool back);
    // What the strip or the grid shows is moved, at the next Configure or Place, just enough that
    // the keyboard's target is wholly visible (as much as fits): after StepFocus and when the focus
    // moves to a neighbour. The strip also shows its current workspace's mini when Configure sees
    // the current workspace change (and at the first Configure after Open), and, after
    // RevealStripEnd, the last mini and Add. Nothing else scrolls by itself: the wheel can scroll
    // the target out of view.
    void RevealStripEnd();

    // A drag of an item's thumbnail: where the pointer is (panel coordinates) and the workspace
    // under it, which is the current one too; 0 over no mini. A window that leaves ends it.
    bool BeginDrag(uint32_t window, int32_t x, int32_t y);
    void MoveDrag(int32_t x, int32_t y);
    void EndDrag();
    bool Dragging() const;
    uint32_t DragWindow() const;
    int32_t DragX() const;
    int32_t DragY() const;
    uint32_t DropWorkspace() const;

    int32_t Scroll() const;
    int32_t MaximumScroll() const;
    void SetScroll(int32_t scroll);
    int32_t StripScroll() const;
    void SetStripScroll(int32_t scroll);

private:
    std::vector<OverviewTarget> FocusOrder() const;
    bool Valid(const OverviewTarget& target) const;
    void Prune(const std::vector<uint32_t>& before);
    void RevealStrip();
    void RevealGrid();

    bool m_open = false;
    OverviewConfig m_config;
    std::vector<uint32_t> m_windows;
    OverviewPlan m_plan;
    bool m_configured = false;
    std::vector<OverviewItemPlace> m_places;
    bool m_placed = false;
    // The block of rows, from the top of the first to the bottom of the last.
    int32_t m_block = 0;
    int32_t m_scroll = 0;
    int32_t m_strip_scroll = 0;
    OverviewTarget m_hover;
    OverviewTarget m_focus;
    uint32_t m_drag_window = 0;
    int32_t m_drag_x = 0;
    int32_t m_drag_y = 0;
    uint32_t m_drop = 0;
    uint32_t m_revealed_current = 0;
    bool m_reveal_strip_focus = false;
    bool m_reveal_strip_end = false;
    bool m_reveal_grid_focus = false;
};

} // namespace FeatherOS::Desktop::Wm

#endif
