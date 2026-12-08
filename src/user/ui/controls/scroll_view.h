#ifndef FEATHEROS_USER_UI_CONTROLS_SCROLL_VIEW_H
#define FEATHEROS_USER_UI_CONTROLS_SCROLL_VIEW_H

#include "../widget.h"

#include <stdint.h>

#include <memory>

namespace FeatherOS::UI
{

// One content widget in a viewport that scrolls on both axes (design 1.6). A bar takes a 12 px
// gutter at the right or the bottom and shows only while its axis overflows; the gutter shrinks
// the viewport, so one bar can make the other axis overflow too, and a bar once needed stays for
// that layout. Where both show, the corner is left empty.
//
// The content is as wide as the viewport, or as its natural width (Measure(Unbounded)) when that is
// wider and the axis scrolls, and as tall as the viewport or its height at that width. It is
// arranged on layout only; scrolling moves a holder, so a long list is not laid out again, and the
// damage of a scroll is the viewport.
//
// Input: a wheel notch is 48 px, Shift turns a vertical wheel horizontal, and a scroll the view
// cannot use (no overflow on that axis, or already at the end) goes on to the next scroll view
// outside. A bar's thumb drags with the pointer captured; a click in the gutter moves a page
// towards it. Arrow keys (24 px), Page Up and Down, Home and End from the view itself or from a
// focused descendant that did not take them. Keeping a focused or revealed widget inside the
// viewport is Widget::Reveal's.
//
// Content that is FramedContent() (a text area) gets its sunken field and its border and focus ring
// from the view: the field fills the whole view, the frame is drawn over the viewport and the bars
// and does not scroll.
class ScrollView : public Widget
{
public:
    static constexpr int32_t Gutter = 12;
    static constexpr int32_t MinimumThumb = 32;
    static constexpr int32_t NotchPixels = 48;
    static constexpr int32_t KeyPixels = 24;
    static constexpr int32_t ThumbWidth = 6;
    static constexpr int32_t ThumbWidthActive = 8;

    // Where a bar's thumb lies along its track (the bar's length).
    struct Thumb
    {
        int32_t position;
        int32_t length;
    };

    // The thumb for an axis that overflows (`content` > `viewport`): its length is the track's
    // share the viewport is of the content but at least MinimumThumb (the whole track when that is
    // shorter), its position the share of the free track the offset is of the largest offset,
    // rounded. 64-bit arithmetic; the first offset is at 0 and the last at the track's end.
    static Thumb ThumbFor(int32_t track, int32_t viewport, int32_t content, int32_t offset,
                          int32_t minimum_thumb = MinimumThumb);
    // The offset for a thumb at `position` (dragging), the inverse of ThumbFor's rounding: 0 to
    // the largest offset.
    static int32_t OffsetFor(int32_t track, int32_t viewport, int32_t content, int32_t position,
                             int32_t minimum_thumb = MinimumThumb);

    ScrollView();

    // The previous content is dropped. The widget must not be in a tree already.
    Widget& SetContent(std::unique_ptr<Widget> content);
    Widget* Content() const;
    // Which axes scroll; an axis that does not has no bar, and the content is as wide (tall) as
    // the viewport. Both by default.
    void SetScrollAxes(bool horizontal, bool vertical);
    // Measure's answer; the view never grows to its content. 0 by 0 by default, so a layout gives
    // it what it gives it.
    void SetPreferredSize(Size size);
    // Makes the view a Tab stop that takes the scrolling keys itself.
    void SetFocusable(bool focusable);

    int32_t OffsetX() const;
    int32_t OffsetY() const;
    // As of the last layout.
    Size ContentSize() const;
    Size ViewportSize() const;
    bool HorizontalBarShown() const;
    bool VerticalBarShown() const;
    // The visible part in the content's coordinates.
    Rectangle ViewportRectangle() const;
    bool ContentFramed() const;
    // The offset, cut to what the last layout allows; a change damages the viewport.
    void ScrollTo(int32_t x, int32_t y);
    // Returns whether the offset changed.
    bool ScrollBy(int64_t dx, int64_t dy);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    void Arrange(const Rectangle& bounds) override;
    bool Focusable() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    void OnReveal(const Rectangle& area) override;

private:
    struct Metrics
    {
        bool horizontal;
        bool vertical;
        int32_t viewport_width;
        int32_t viewport_height;
        int32_t content_width;
        int32_t content_height;
    };

    Metrics Compute(int32_t width, int32_t height);
    void MoveHolder();

    Widget* m_viewport;
    Widget* m_holder;
    Widget* m_vertical_bar;
    Widget* m_horizontal_bar;
    Widget* m_frame;
    Widget* m_content;
    bool m_scroll_x;
    bool m_scroll_y;
    bool m_focusable;
    Size m_preferred;
    Metrics m_metrics;
    int32_t m_offset_x;
    int32_t m_offset_y;
};

} // namespace FeatherOS::UI

#endif
