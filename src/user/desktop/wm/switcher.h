#ifndef FEATHEROS_USER_DESKTOP_WM_SWITCHER_H
#define FEATHEROS_USER_DESKTOP_WM_SWITCHER_H

#include "user/desktop/wm/geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

// The window switcher's model (design M40 1.8, D14): the list of windows, the selection and its
// steps, the box's layout from the prototype's `.swbox` and `.swi`, and the scroll that keeps the
// selected item in view. Pure: no fonts (a label's width is the view's), no scene, no clock. What
// a commit does is the compositor's.
namespace FeatherOS::Desktop::Wm
{

// `.swbox`: a 1 px border, padding 12 and gap 8, at most the output less 12 on each side.
constexpr int32_t SwitcherBorder = 1;
constexpr int32_t SwitcherPadding = 12;
constexpr int32_t SwitcherGap = 8;
constexpr int32_t SwitcherOutputMargin = 12;
// `.swi`: a 2 px border, padding 8, a gap of 7 between thumbnail and label, at least 120 wide.
constexpr int32_t SwitcherItemBorder = 2;
constexpr int32_t SwitcherItemPadding = 8;
constexpr int32_t SwitcherItemGap = 7;
constexpr int32_t SwitcherItemMinimumWidth = 120;
// `.swn`: an 18 px tile, a gap of 6, and at most 180 wide with the name.
constexpr int32_t SwitcherLabelHeight = 18;
constexpr int32_t SwitcherLabelGap = 6;
constexpr int32_t SwitcherLabelMaximum = 180;
// The largest thumbnail, which `thumb(w, 180, 112)` fits a window into.
constexpr int32_t SwitcherThumbWidth = 180;
constexpr int32_t SwitcherThumbHeight = 112;

// What the layout needs of one item: the size its thumbnail is drawn at, and the label's width
// (the tile, its gap and the name, cut to SwitcherLabelMaximum).
struct SwitcherItemSize
{
    Size thumbnail{0, 0};
    int32_t label_width = 0;
};

// Where the parts of an item are, in the box's coordinates with the scroll applied: the item with
// its border, then the thumbnail and the label inside it.
struct SwitcherItemPlace
{
    Rectangle item{0, 0, 0, 0};
    Rectangle thumbnail{0, 0, 0, 0};
    Rectangle label{0, 0, 0, 0};
};

class Switcher
{
public:
    // The interface scale in thousandths (D35): the constants above are design pixels, and Place,
    // Box and ItemPlace give device pixels. Set before Place; the sizes given to Place are
    // already device pixels.
    void SetScale(int32_t scale);
    int32_t Scale() const;

    // Opens on `windows` (top first, not empty): the first step goes to the second window (the
    // only one when there is one), or the last one when `back`. `held` means a key held down
    // opened it, which the release of that key commits. False, and nothing opened, for no window.
    bool Open(const std::vector<uint32_t>& windows, bool back, bool held);
    void Close();
    bool IsOpen() const;
    bool Held() const;
    const std::vector<uint32_t>& Windows() const;

    int Selected() const;
    // 0 for none.
    uint32_t SelectedWindow() const;
    // One step on or back, wrapping.
    void Step(bool back);
    // False for an index outside the list.
    bool Select(int index);
    // A window that goes leaves the list; a selected one passes the selection on to the next in
    // the list (the first after the last), and an empty list closes. False when it is not there.
    bool Remove(uint32_t window);

    // Lays the items out (one size for each window) in an output and brings the selected item
    // into view, scrolling the least. The box is centred in the output.
    void Place(const std::vector<SwitcherItemSize>& sizes, Size output);
    bool Placed() const;
    // The box in the output.
    Rectangle Box() const;
    int32_t Scroll() const;
    // For restoring a state read from a scene file: cut to what the items allow.
    void SetScroll(int32_t scroll);
    int32_t MaximumScroll() const;
    SwitcherItemPlace ItemPlace(size_t index) const;
    // The item at a point in the box's coordinates; -1 for a gap, the padding, the border and
    // anything outside.
    int ItemAt(int32_t x, int32_t y) const;

private:
    void Reveal();
    int32_t ItemLeft(size_t index) const;

    bool m_open = false;
    bool m_held = false;
    std::vector<uint32_t> m_windows;
    int m_selected = 0;
    std::vector<SwitcherItemSize> m_sizes;
    std::vector<int32_t> m_widths;
    bool m_placed = false;
    Size m_output{0, 0};
    Rectangle m_box{0, 0, 0, 0};
    int32_t m_item_height = 0;
    int32_t m_content = 0;
    int32_t m_scroll = 0;
    int32_t m_scale = 1000;
};

} // namespace FeatherOS::Desktop::Wm

#endif
