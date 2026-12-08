#include "scroll_view.h"

#include "../fade.h"

#include <algorithm>
#include <stdint.h>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;

// `text` at 30% and 48% (the prototype's color-mix), of 255 and rounded.
constexpr uint32_t ThumbAlpha = 77;
constexpr uint32_t ThumbHoverAlpha = 122;

// A widget with no pixels of its own: the viewport that clips and the holder that moves.
class Passive : public Widget
{
public:
    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }
};

void PaintFrame(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box, bool focused,
                int32_t border, int32_t radius, int32_t ring)
{
    canvas.StrokeRoundedRectangle(box, radius, border, focused ? theme.accent : theme.line);
    if (focused)
    {
        canvas.StrokeRoundedRectangle({box.x + border, box.y + border,
                                       std::max(0, box.width - 2 * border),
                                       std::max(0, box.height - 2 * border)},
                                      std::max(0, radius - border), ring, theme.accent);
    }
}

// Drawn over the viewport and the bars so that scrolled content never covers it; a pointer goes
// through it.
class Frame : public Widget
{
public:
    explicit Frame(const ScrollView& owner) : m_owner(owner) {}

    Rectangle HitBounds() const override
    {
        return {0, 0, 0, 0};
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        if (!m_owner.ContentFramed())
        {
            return;
        }
        const Rectangle bounds = Bounds();
        const Rectangle box{0, 0, bounds.width, bounds.height};
        const bool focused = m_owner.Content()->Focused();
        if (!Faded(*this))
        {
            PaintFrame(canvas, context.theme, box, focused, BorderWidth(context.theme),
                       Px(RadiusSmall), Px(1));
            return;
        }
        PaintFaded(canvas, box, DisabledOpacity,
                   [&](Graphics::Canvas& scratch)
                   {
                       PaintFrame(scratch, context.theme, box, focused, BorderWidth(context.theme),
                                  Px(RadiusSmall), Px(1));
                   });
    }

private:
    const ScrollView& m_owner;
};

int64_t PageFor(int64_t viewport)
{
    return std::max<int64_t>(1, viewport * 9 / 10);
}

// How far the content must move so that [start, start + size) lies inside [0, view), start being
// relative to the viewport's origin. A part larger than the view stays when it covers any of it and
// otherwise shows its start.
int64_t RevealDelta(int64_t start, int64_t size, int64_t view)
{
    size = std::max<int64_t>(size, 0);
    if (size > view)
    {
        const bool visible = start < view && start + size > 0;
        return visible ? 0 : start;
    }
    if (start < 0)
    {
        return start;
    }
    if (start + size > view)
    {
        return start + size - view;
    }
    return 0;
}

class ScrollBar : public Widget
{
public:
    ScrollBar(ScrollView& owner, bool vertical) : m_owner(owner), m_vertical(vertical) {}

    bool StateAffectsPaint() const override
    {
        return true;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        if (!Faded(*this))
        {
            PaintBar(canvas, context.theme);
            return;
        }
        const Rectangle bounds = Bounds();
        PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
                   [&](Graphics::Canvas& scratch) { PaintBar(scratch, context.theme); });
    }

    bool OnPointer(const PointerEvent& event) override
    {
        const int32_t along = m_vertical ? event.position.y : event.position.x;
        switch (event.kind)
        {
        case PointerKind::Enter:
        case PointerKind::Move:
        {
            const bool before = OverThumb();
            m_along = along;
            if (m_dragging && (event.buttons & static_cast<uint8_t>(Button::Left)) != 0)
            {
                Drag(along);
                return true;
            }
            if (before != OverThumb())
            {
                Invalidate();
            }
            return false;
        }
        case PointerKind::Leave:
            m_along = INT32_MIN;
            Invalidate();
            return false;
        case PointerKind::Press:
        {
            if (event.button != Button::Left)
            {
                return false;
            }
            m_along = along;
            const ScrollView::Thumb thumb = CurrentThumb();
            if (thumb.length <= 0)
            {
                return false;
            }
            m_pressing = true;
            if (along >= thumb.position && along - thumb.position < thumb.length)
            {
                m_dragging = true;
                m_grab = along - thumb.position;
                Invalidate();
            }
            else
            {
                Page(along < thumb.position ? -1 : 1);
            }
            return true;
        }
        case PointerKind::Release:
            if (event.button != Button::Left || !m_pressing)
            {
                return false;
            }
            m_pressing = false;
            if (m_dragging)
            {
                m_dragging = false;
                Invalidate();
            }
            return true;
        case PointerKind::Cancel:
            m_pressing = false;
            if (m_dragging)
            {
                m_dragging = false;
                Invalidate();
            }
            return false;
        default:
            return false;
        }
    }

private:
    int32_t Track() const
    {
        const Rectangle bounds = Bounds();
        return m_vertical ? bounds.height : bounds.width;
    }

    ScrollView::Thumb CurrentThumb() const
    {
        const Size viewport = m_owner.ViewportSize();
        const Size content = m_owner.ContentSize();
        const int32_t view = m_vertical ? viewport.height : viewport.width;
        const int32_t total = m_vertical ? content.height : content.width;
        if (total <= view)
        {
            return {0, 0};
        }
        return ScrollView::ThumbFor(Track(), view, total,
                                    m_vertical ? m_owner.OffsetY() : m_owner.OffsetX(),
                                    Px(ScrollView::MinimumThumb));
    }

    bool OverThumb() const
    {
        const ScrollView::Thumb thumb = CurrentThumb();
        return Hovered() && m_along >= thumb.position &&
               static_cast<int64_t>(m_along) - thumb.position < thumb.length;
    }

    void Drag(int32_t along)
    {
        const Size viewport = m_owner.ViewportSize();
        const Size content = m_owner.ContentSize();
        const int64_t position = static_cast<int64_t>(along) - m_grab;
        const int32_t view = m_vertical ? viewport.height : viewport.width;
        const int32_t total = m_vertical ? content.height : content.width;
        const int32_t clamped = Saturate(std::clamp<int64_t>(position, 0, INT32_MAX));
        const int32_t offset =
            ScrollView::OffsetFor(Track(), view, total, clamped, Px(ScrollView::MinimumThumb));
        if (m_vertical)
        {
            m_owner.ScrollTo(m_owner.OffsetX(), offset);
        }
        else
        {
            m_owner.ScrollTo(offset, m_owner.OffsetY());
        }
    }

    void Page(int direction)
    {
        const Size viewport = m_owner.ViewportSize();
        const int64_t page = PageFor(m_vertical ? viewport.height : viewport.width) * direction;
        m_owner.ScrollBy(m_vertical ? 0 : page, m_vertical ? page : 0);
    }

    void PaintBar(Graphics::Canvas& canvas, const Theme& theme)
    {
        const Rectangle bounds = Bounds();
        const bool contrast = theme.family == Family::HighContrast;
        if (contrast)
        {
            canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.sunken);
        }
        const ScrollView::Thumb thumb = CurrentThumb();
        if (thumb.length <= 0)
        {
            return;
        }
        const bool over = OverThumb();
        const bool active = m_dragging && !contrast;
        const int32_t across = m_vertical ? bounds.width : bounds.height;
        const int32_t width =
            std::min(across, Px(contrast || active || over ? ScrollView::ThumbWidthActive
                                                           : ScrollView::ThumbWidth));
        const int32_t inset = (across - width) / 2;
        Graphics::Color color =
            Graphics::WithAlpha(theme.text, over ? ThumbHoverAlpha : ThumbAlpha);
        if (contrast)
        {
            color = theme.text;
        }
        else if (active)
        {
            color = theme.accent;
        }
        // The prototype's thumb is a transparent border round the pill, so the pill stops short of
        // the thumb's ends by as much as it is inset from the track's sides.
        const int32_t end = thumb.length > 2 * inset + width ? inset : 0;
        const int32_t along = thumb.position + end;
        const int32_t length = thumb.length - 2 * end;
        const Rectangle pill = m_vertical ? Rectangle{inset, along, width, length}
                                          : Rectangle{along, inset, length, width};
        canvas.FillRoundedRectangle(pill, width / 2, color);
    }

    ScrollView& m_owner;
    bool m_vertical;
    bool m_dragging = false;
    bool m_pressing = false;
    int32_t m_grab = 0;
    int32_t m_along = INT32_MIN;
};

} // namespace

ScrollView::Thumb ScrollView::ThumbFor(int32_t track, int32_t viewport, int32_t content,
                                       int32_t offset, int32_t minimum_thumb)
{
    if (track <= 0)
    {
        return {0, 0};
    }
    const int64_t view = std::max(viewport, 0);
    if (content <= view)
    {
        return {0, track};
    }
    const int64_t range = static_cast<int64_t>(content) - view;
    const int64_t length = std::max<int64_t>(static_cast<int64_t>(track) * view / content,
                                             std::min(minimum_thumb, track));
    const int64_t free_track = track - length;
    const int64_t at = std::clamp<int64_t>(offset, 0, range);
    return {static_cast<int32_t>((free_track * at + range / 2) / range),
            static_cast<int32_t>(length)};
}

int32_t ScrollView::OffsetFor(int32_t track, int32_t viewport, int32_t content, int32_t position,
                              int32_t minimum_thumb)
{
    const Thumb thumb = ThumbFor(track, viewport, content, 0, minimum_thumb);
    const int64_t free_track = static_cast<int64_t>(track) - thumb.length;
    const int64_t range = static_cast<int64_t>(content) - std::max(viewport, 0);
    if (track <= 0 || free_track <= 0 || range <= 0)
    {
        return 0;
    }
    const int64_t at = std::clamp<int64_t>(position, 0, free_track);
    return static_cast<int32_t>((at * range + free_track / 2) / free_track);
}

ScrollView::ScrollView()
    : m_viewport(nullptr), m_holder(nullptr), m_vertical_bar(nullptr), m_horizontal_bar(nullptr),
      m_frame(nullptr), m_content(nullptr), m_scroll_x(true), m_scroll_y(true), m_focusable(false),
      m_preferred{0, 0}, m_metrics{false, false, 0, 0, 0, 0}, m_offset_x(0), m_offset_y(0)
{
    SetRole(Role::ScrollView);
    m_viewport = &Add(std::make_unique<Passive>());
    m_holder = &m_viewport->Add(std::make_unique<Passive>());
    m_vertical_bar = &Add(std::make_unique<ScrollBar>(*this, true));
    m_horizontal_bar = &Add(std::make_unique<ScrollBar>(*this, false));
    m_frame = &Add(std::make_unique<Frame>(*this));
}

bool ScrollView::ContentFramed() const
{
    return m_content != nullptr && m_content->Visible() && m_content->FramedContent();
}

Rectangle ScrollView::ViewportRectangle() const
{
    return {m_offset_x, m_offset_y, m_metrics.viewport_width, m_metrics.viewport_height};
}

void ScrollView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!ContentFramed())
    {
        return;
    }
    const Rectangle bounds = Bounds();
    const Rectangle box{0, 0, bounds.width, bounds.height};
    if (!Faded(*this))
    {
        canvas.FillRoundedRectangle(box, Px(RadiusSmall), context.theme.sunken);
        return;
    }
    PaintFaded(canvas, box, DisabledOpacity, [&](Graphics::Canvas& scratch)
               { scratch.FillRoundedRectangle(box, Px(RadiusSmall), context.theme.sunken); });
}

Widget& ScrollView::SetContent(std::unique_ptr<Widget> content)
{
    if (m_content != nullptr)
    {
        m_holder->Remove(*m_content);
        m_content = nullptr;
    }
    m_content = &m_holder->Add(std::move(content));
    InvalidateLayout();
    return *m_content;
}

Widget* ScrollView::Content() const
{
    return m_content;
}

void ScrollView::SetScrollAxes(bool horizontal, bool vertical)
{
    if (horizontal != m_scroll_x || vertical != m_scroll_y)
    {
        m_scroll_x = horizontal;
        m_scroll_y = vertical;
        InvalidateLayout();
    }
}

void ScrollView::SetPreferredSize(Size size)
{
    m_preferred = {std::max(size.width, 0), std::max(size.height, 0)};
    InvalidateLayout();
}

void ScrollView::SetFocusable(bool focusable)
{
    if (focusable != m_focusable)
    {
        m_focusable = focusable;
        FocusableChanged();
    }
}

int32_t ScrollView::OffsetX() const
{
    return m_offset_x;
}

int32_t ScrollView::OffsetY() const
{
    return m_offset_y;
}

Size ScrollView::ContentSize() const
{
    return {m_metrics.content_width, m_metrics.content_height};
}

Size ScrollView::ViewportSize() const
{
    return {m_metrics.viewport_width, m_metrics.viewport_height};
}

bool ScrollView::HorizontalBarShown() const
{
    return m_metrics.horizontal;
}

bool ScrollView::VerticalBarShown() const
{
    return m_metrics.vertical;
}

void ScrollView::ScrollTo(int32_t x, int32_t y)
{
    const int64_t max_x = std::max(0, m_metrics.content_width - m_metrics.viewport_width);
    const int64_t max_y = std::max(0, m_metrics.content_height - m_metrics.viewport_height);
    const int32_t next_x = static_cast<int32_t>(std::clamp<int64_t>(x, 0, max_x));
    const int32_t next_y = static_cast<int32_t>(std::clamp<int64_t>(y, 0, max_y));
    if (next_x == m_offset_x && next_y == m_offset_y)
    {
        return;
    }
    m_offset_x = next_x;
    m_offset_y = next_y;
    MoveHolder();
    m_vertical_bar->Invalidate();
    m_horizontal_bar->Invalidate();
    // What a collection below lists as visible depends on the offset.
    Notify(SemanticEvent::Children);
}

bool ScrollView::ScrollBy(int64_t dx, int64_t dy)
{
    const int32_t before_x = m_offset_x;
    const int32_t before_y = m_offset_y;
    ScrollTo(Saturate(static_cast<int64_t>(m_offset_x) + dx),
             Saturate(static_cast<int64_t>(m_offset_y) + dy));
    return before_x != m_offset_x || before_y != m_offset_y;
}

void ScrollView::MoveHolder()
{
    m_holder->Arrange(
        {-m_offset_x, -m_offset_y, m_metrics.content_width, m_metrics.content_height});
}

Size ScrollView::Measure(int32_t available_width)
{
    const int32_t width = Px(m_preferred.width);
    return {available_width == Unbounded ? width : std::min(width, available_width),
            Px(m_preferred.height)};
}

ScrollView::Metrics ScrollView::Compute(int32_t width, int32_t height)
{
    Metrics metrics{false, false, 0, 0, 0, 0};
    const bool has_content = m_content != nullptr && m_content->Visible();
    int32_t natural_width = 0;
    if (has_content && m_scroll_x)
    {
        natural_width = std::max(0, m_content->Measure(Unbounded).width);
    }
    struct Known
    {
        int32_t width;
        int32_t height;
    };
    Known known[3];
    size_t known_count = 0;
    const auto height_at = [&](int32_t content_width)
    {
        for (size_t index = 0; index < known_count; ++index)
        {
            if (known[index].width == content_width)
            {
                return known[index].height;
            }
        }
        const int32_t measured = std::max(0, m_content->Measure(content_width).height);
        if (known_count < 3)
        {
            known[known_count++] = {content_width, measured};
        }
        return measured;
    };
    // A bar's gutter narrows the viewport, which can make the other axis overflow; a bar is never
    // taken back, so this settles in at most three rounds.
    for (int round = 0; round < 3; ++round)
    {
        metrics.viewport_width = std::max(0, width - (metrics.vertical ? Px(Gutter) : 0));
        metrics.viewport_height = std::max(0, height - (metrics.horizontal ? Px(Gutter) : 0));
        metrics.content_width =
            m_scroll_x ? std::max(natural_width, metrics.viewport_width) : metrics.viewport_width;
        const int32_t natural_height = has_content ? height_at(metrics.content_width) : 0;
        metrics.content_height = m_scroll_y ? std::max(natural_height, metrics.viewport_height)
                                            : metrics.viewport_height;
        const bool horizontal =
            metrics.horizontal || (m_scroll_x && natural_width > metrics.viewport_width);
        const bool vertical =
            metrics.vertical || (m_scroll_y && natural_height > metrics.viewport_height);
        if (horizontal == metrics.horizontal && vertical == metrics.vertical)
        {
            break;
        }
        metrics.horizontal = horizontal;
        metrics.vertical = vertical;
    }
    return metrics;
}

void ScrollView::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const Rectangle own = Bounds();
    m_metrics = Compute(own.width, own.height);
    const int64_t max_x = std::max(0, m_metrics.content_width - m_metrics.viewport_width);
    const int64_t max_y = std::max(0, m_metrics.content_height - m_metrics.viewport_height);
    m_offset_x = static_cast<int32_t>(std::clamp<int64_t>(m_offset_x, 0, max_x));
    m_offset_y = static_cast<int32_t>(std::clamp<int64_t>(m_offset_y, 0, max_y));
    m_viewport->Arrange({0, 0, m_metrics.viewport_width, m_metrics.viewport_height});
    MoveHolder();
    if (m_content != nullptr)
    {
        m_content->Arrange({0, 0, m_metrics.content_width, m_metrics.content_height});
    }
    const int32_t bar_width = std::min(Px(Gutter), own.width);
    const int32_t bar_height = std::min(Px(Gutter), own.height);
    m_vertical_bar->Arrange(m_metrics.vertical ? Rectangle{own.width - bar_width, 0, bar_width,
                                                           m_metrics.viewport_height}
                                               : Rectangle{0, 0, 0, 0});
    m_horizontal_bar->Arrange(m_metrics.horizontal ? Rectangle{0, own.height - bar_height,
                                                               m_metrics.viewport_width, bar_height}
                                                   : Rectangle{0, 0, 0, 0});
    m_vertical_bar->Invalidate();
    m_horizontal_bar->Invalidate();
    m_frame->Arrange({0, 0, own.width, own.height});
}

bool ScrollView::Focusable() const
{
    return m_focusable;
}

int32_t ScrollView::FocusRadius() const
{
    return Px(RadiusSmall);
}

bool ScrollView::StateAffectsPaint() const
{
    return false;
}

bool ScrollView::OnPointer(const PointerEvent& event)
{
    if (event.kind != PointerKind::Scroll)
    {
        return false;
    }
    int64_t dx = static_cast<int64_t>(event.scroll_x) * Px(NotchPixels);
    int64_t dy = static_cast<int64_t>(event.scroll_y) * Px(NotchPixels);
    if ((event.modifiers & Mask(Modifier::Shift)) != 0 && dx == 0)
    {
        dx = dy;
        dy = 0;
    }
    return ScrollBy(dx, dy);
}

bool ScrollView::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if ((event.modifiers & blockers) != 0)
    {
        return false;
    }
    const bool vertical = m_metrics.content_height > m_metrics.viewport_height;
    const bool horizontal = m_metrics.content_width > m_metrics.viewport_width;
    int64_t dx = 0;
    int64_t dy = 0;
    switch (event.code)
    {
    case KeyUp:
    case KeyDown:
        if (!vertical)
        {
            return false;
        }
        dy = event.code == KeyUp ? -Px(KeyPixels) : Px(KeyPixels);
        break;
    case KeyLeft:
    case KeyRight:
        if (!horizontal)
        {
            return false;
        }
        dx = event.code == KeyLeft ? -Px(KeyPixels) : Px(KeyPixels);
        break;
    case KeyPageUp:
    case KeyPageDown:
        if (!vertical)
        {
            return false;
        }
        dy = PageFor(m_metrics.viewport_height) * (event.code == KeyPageUp ? -1 : 1);
        break;
    case KeyHome:
    case KeyEnd:
    {
        if (!vertical && !horizontal)
        {
            return false;
        }
        const int64_t far = INT32_MAX;
        const int64_t move = event.code == KeyHome ? -far : far;
        (vertical ? dy : dx) = move;
        break;
    }
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        ScrollBy(dx, dy);
    }
    return true;
}

void ScrollView::OnReveal(const Rectangle& area)
{
    ScrollBy(m_scroll_x ? RevealDelta(area.x, area.width, m_metrics.viewport_width) : 0,
             m_scroll_y ? RevealDelta(area.y, area.height, m_metrics.viewport_height) : 0);
}

} // namespace FeatherOS::UI
