#include "text_field.h"

#include "../../text/utf8.h"
#include "../clipboard.h"
#include "../fade.h"
#include "../fonts.h"
#include "../window.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeypadEnter = 96;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDelete = 111;

Rectangle Inset(const Rectangle& rectangle, int32_t amount)
{
    return {rectangle.x + amount, rectangle.y + amount, std::max(0, rectangle.width - 2 * amount),
            std::max(0, rectangle.height - 2 * amount)};
}

} // namespace

TextField::TextField(Window& window)
    : m_window(window), m_buffer(TextBuffer::FieldLimit, false), m_read_only(false),
      m_preferred_width(DefaultWidth), m_scroll(0), m_caret_lit(true), m_blink_timer(0),
      m_dragging(false), m_drag_x(0), m_drag_timer(0)
{
    SetRole(Role::TextField);
    SetPointerShape(PointerId::Text);
}

const std::string& TextField::Text() const
{
    return m_buffer.Text();
}

const TextBuffer& TextField::Buffer() const
{
    return m_buffer;
}

bool TextField::SetText(std::string_view text)
{
    if (!m_buffer.SetText(text))
    {
        return false;
    }
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    return true;
}

void TextField::SelectAll()
{
    m_buffer.SelectAll();
    UpdateScroll(CurrentBorder());
    InvalidateInside();
}

void TextField::SetCaret(size_t offset, bool extend)
{
    m_buffer.MoveTo(offset, extend);
    UpdateScroll(CurrentBorder());
    InvalidateInside();
}

const std::string& TextField::Placeholder() const
{
    return m_placeholder;
}

void TextField::SetPlaceholder(std::string_view placeholder)
{
    if (m_placeholder != placeholder)
    {
        m_placeholder.assign(placeholder);
        InvalidateInside();
    }
}

const std::string& TextField::Error() const
{
    return m_error;
}

void TextField::SetError(std::string_view message)
{
    if (m_error != message)
    {
        m_error.assign(message);
        Invalidate();
        InvalidateLayout();
    }
}

bool TextField::ReadOnly() const
{
    return m_read_only;
}

void TextField::SetReadOnly(bool read_only)
{
    m_read_only = read_only;
}

void TextField::SetPreferredWidth(int32_t width)
{
    if (m_preferred_width != width)
    {
        m_preferred_width = std::max(0, width);
        InvalidateLayout();
    }
}

void TextField::SetOnChanged(std::function<void()> callback)
{
    m_on_changed = std::move(callback);
}

void TextField::SetOnActivated(std::function<void()> callback)
{
    m_on_activated = std::move(callback);
}

int32_t TextField::ScrollOffset() const
{
    return m_scroll;
}

bool TextField::CaretLit() const
{
    return m_caret_lit;
}

bool TextField::Blinking() const
{
    return m_blink_timer != 0;
}

int32_t TextField::BorderFor(const Theme& theme)
{
    return theme.family == Family::HighContrast ? ContrastBorderWidth : 1;
}

int32_t TextField::CurrentBorder() const
{
    const Root* root = GetRoot();
    return root != nullptr ? BorderFor(root->GetTheme()) : 1;
}

TextField::Geometry TextField::GeometryFor(int32_t border) const
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    Geometry geometry;
    geometry.border = border;
    geometry.content_left = border + PaddingX;
    geometry.content_width = std::max(0, Bounds().width - 2 * geometry.content_left);
    geometry.line_height = font.LineHeight();
    geometry.text_top = border + (ControlHeight - 2 * border - geometry.line_height) / 2;
    return geometry;
}

int32_t TextField::PrefixWidth(size_t offset) const
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    const std::string& text = m_buffer.Text();
    offset = std::min(offset, text.size());
    int64_t width = 0;
    for (size_t at = 0; at < offset;)
    {
        size_t used = 0;
        width += font.Advance(Text::DecodeNext(text.data() + at, text.size() - at, &used));
        at += used;
    }
    return Saturate(width);
}

// The boundary nearest to `x`, in the text's own coordinates.
size_t TextField::OffsetAt(int32_t x) const
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    const std::string& text = m_buffer.Text();
    int64_t pen = 0;
    for (size_t at = 0; at < text.size();)
    {
        size_t used = 0;
        const int32_t advance =
            font.Advance(Text::DecodeNext(text.data() + at, text.size() - at, &used));
        if (2 * static_cast<int64_t>(x) < 2 * pen + advance)
        {
            return at;
        }
        pen += advance;
        at += used;
    }
    return text.size();
}

// Scrolls the least that shows the caret, never past the text's end and its caret (so the caret
// at the end is whole).
bool TextField::UpdateScroll(int32_t border)
{
    const Geometry geometry = GeometryFor(border);
    int32_t scroll = 0;
    if (geometry.content_width > 0)
    {
        const int32_t caret = PrefixWidth(m_buffer.Caret());
        const int32_t end = PrefixWidth(m_buffer.Size());
        const int32_t most =
            std::max(0, Saturate(static_cast<int64_t>(end) + 1 - geometry.content_width));
        scroll = std::clamp(m_scroll, 0, most);
        if (caret < scroll)
        {
            scroll = caret;
        }
        else if (caret - scroll > geometry.content_width - 1)
        {
            scroll = caret - (geometry.content_width - 1);
        }
        scroll = std::clamp(scroll, 0, most);
    }
    const bool changed = scroll != m_scroll;
    m_scroll = scroll;
    return changed;
}

Rectangle TextField::CaretRectangle() const
{
    const Geometry geometry = GeometryFor(CurrentBorder());
    return {geometry.content_left - m_scroll + PrefixWidth(m_buffer.Caret()), geometry.text_top, 1,
            geometry.line_height};
}

void TextField::InvalidateInside()
{
    const int32_t border = CurrentBorder();
    Invalidate(Inset({0, 0, Bounds().width, ControlHeight}, border));
}

void TextField::InvalidateCaret()
{
    Invalidate(CaretRectangle());
}

void TextField::RestartBlink()
{
    CancelBlink();
    const bool was_dark = !m_caret_lit;
    m_caret_lit = true;
    if (was_dark && Focused() && !m_buffer.HasSelection())
    {
        InvalidateCaret();
    }
    if (Focused() && Active() && !ReduceMotion())
    {
        m_blink_timer = m_window.AddRepeating(BlinkMs, [this] { Blink(); }, this);
    }
}

void TextField::CancelBlink()
{
    if (m_blink_timer != 0)
    {
        m_window.CancelTimer(m_blink_timer);
        m_blink_timer = 0;
    }
}

void TextField::Blink()
{
    if (!Focused() || !Active() || ReduceMotion())
    {
        const bool was_dark = !m_caret_lit;
        CancelBlink();
        m_caret_lit = true;
        if (was_dark && Active() && !m_buffer.HasSelection())
        {
            InvalidateCaret();
        }
        return;
    }
    m_caret_lit = !m_caret_lit;
    if (!m_buffer.HasSelection())
    {
        InvalidateCaret();
    }
}

void TextField::StopDrag()
{
    m_dragging = false;
    if (m_drag_timer != 0)
    {
        m_window.CancelTimer(m_drag_timer);
        m_drag_timer = 0;
    }
}

void TextField::AutoScroll()
{
    if (!m_dragging)
    {
        StopDrag();
        return;
    }
    const Geometry geometry = GeometryFor(CurrentBorder());
    const size_t caret = m_buffer.Caret();
    if (m_drag_x < geometry.content_left)
    {
        m_buffer.MoveTo(m_buffer.PreviousBoundary(caret), true);
    }
    else if (m_drag_x > geometry.content_left + geometry.content_width)
    {
        m_buffer.MoveTo(m_buffer.NextBoundary(caret), true);
    }
    UpdateScroll(geometry.border);
    InvalidateInside();
}

void TextField::Touched(bool text_changed, bool selection_moved)
{
    const bool scrolled = UpdateScroll(CurrentBorder());
    if (text_changed || selection_moved || scrolled)
    {
        InvalidateInside();
    }
    RestartBlink();
    if (text_changed && m_on_changed)
    {
        const std::function<void()> callback = m_on_changed;
        callback();
    }
}

Size TextField::Measure(int32_t available_width)
{
    int32_t height = ControlHeight;
    if (!m_error.empty())
    {
        height += MessageGap + FontOf(TypeRole::Body).LineHeight();
    }
    return {available_width != Unbounded ? available_width : m_preferred_width, height};
}

void TextField::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    if (UpdateScroll(CurrentBorder()))
    {
        InvalidateInside();
    }
}

Rectangle TextField::HitBounds() const
{
    const Rectangle bounds = Bounds();
    return {bounds.x, bounds.y, bounds.width, std::min(bounds.height, ControlHeight)};
}

bool TextField::Focusable() const
{
    return true;
}

bool TextField::ShowsFocusRing() const
{
    return false;
}

bool TextField::StateAffectsPaint() const
{
    return true;
}

void TextField::OnFocus(bool focused)
{
    if (focused)
    {
        RestartBlink();
    }
    else
    {
        CancelBlink();
        StopDrag();
        m_caret_lit = true;
    }
}

bool TextField::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const Geometry geometry = GeometryFor(CurrentBorder());
        const size_t offset = OffsetAt(event.position.x - geometry.content_left + m_scroll);
        if (event.click_count >= 3)
        {
            m_buffer.SelectAll();
        }
        else if (event.click_count == 2)
        {
            m_buffer.SelectWordAt(offset);
        }
        else
        {
            m_buffer.MoveTo(offset, (event.modifiers & Mask(Modifier::Shift)) != 0);
        }
        m_dragging = true;
        m_drag_x = event.position.x;
        Touched(false, true);
        return true;
    }
    case PointerKind::Move:
    {
        if (!m_dragging)
        {
            return false;
        }
        const Geometry geometry = GeometryFor(CurrentBorder());
        m_drag_x = event.position.x;
        const int32_t right = geometry.content_left + geometry.content_width;
        const int32_t at = std::clamp(event.position.x, geometry.content_left,
                                      std::max(geometry.content_left, right));
        m_buffer.MoveTo(OffsetAt(at - geometry.content_left + m_scroll), true);
        const bool outside = event.position.x < geometry.content_left || event.position.x > right;
        if (outside && m_drag_timer == 0)
        {
            m_drag_timer = m_window.AddRepeating(AutoScrollMs, [this] { AutoScroll(); }, this);
        }
        else if (!outside && m_drag_timer != 0)
        {
            m_window.CancelTimer(m_drag_timer);
            m_drag_timer = 0;
        }
        UpdateScroll(geometry.border);
        InvalidateInside();
        RestartBlink();
        return true;
    }
    case PointerKind::Release:
        if (event.button != Button::Left || !m_dragging)
        {
            return false;
        }
        StopDrag();
        return true;
    case PointerKind::Cancel:
        StopDrag();
        return false;
    default:
        return false;
    }
}

bool TextField::OnKey(const KeyEvent& event)
{
    if (event.action == KeyAction::Release)
    {
        return true;
    }
    const uint8_t modifiers = event.modifiers & static_cast<uint8_t>(~Mask(Modifier::CapsLock));
    if ((modifiers & (Mask(Modifier::Alt) | Mask(Modifier::Super))) != 0)
    {
        return false;
    }
    const bool shift = (modifiers & Mask(Modifier::Shift)) != 0;
    const bool control = (modifiers & Mask(Modifier::Control)) != 0;
    const size_t caret = m_buffer.Caret();
    const size_t anchor = m_buffer.Anchor();
    bool text_changed = false;
    switch (event.code)
    {
    case KeyEnter:
    case KeypadEnter:
        if (control)
        {
            return false;
        }
        RestartBlink();
        if (event.action == KeyAction::Press && m_on_activated)
        {
            const std::function<void()> callback = m_on_activated;
            callback();
        }
        return true;
    case KeyLeft:
        control ? m_buffer.MoveWordLeft(shift) : m_buffer.MoveLeft(shift);
        break;
    case KeyRight:
        control ? m_buffer.MoveWordRight(shift) : m_buffer.MoveRight(shift);
        break;
    case KeyHome:
        m_buffer.MoveHome(shift);
        break;
    case KeyEnd:
        m_buffer.MoveEnd(shift);
        break;
    case KeyBackspace:
        if (m_read_only)
        {
            return false;
        }
        text_changed = control ? m_buffer.BackspaceWord() : m_buffer.Backspace();
        break;
    case KeyDelete:
        if (m_read_only)
        {
            return false;
        }
        text_changed = control ? m_buffer.DeleteWord() : m_buffer.Delete();
        break;
    case KeyA:
        if (!control)
        {
            return false;
        }
        m_buffer.SelectAll();
        break;
    case KeyC:
        if (!control)
        {
            return false;
        }
        if (m_buffer.HasSelection())
        {
            Clipboard::Set(m_buffer.Selected());
        }
        break;
    case KeyX:
        if (!control || m_read_only)
        {
            return false;
        }
        if (m_buffer.HasSelection())
        {
            Clipboard::Set(m_buffer.Selected());
            text_changed = m_buffer.DeleteSelection();
        }
        break;
    case KeyV:
        if (!control || m_read_only)
        {
            return false;
        }
        text_changed = m_buffer.Paste(Clipboard::Get());
        break;
    default:
        return false;
    }
    Touched(text_changed, m_buffer.Caret() != caret || m_buffer.Anchor() != anchor);
    return true;
}

bool TextField::OnText(char32_t code_point)
{
    if (m_read_only)
    {
        return false;
    }
    const bool inserted = m_buffer.Insert(code_point);
    Touched(inserted, inserted);
    return true;
}

void TextField::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    // A theme with another border width moves the content box.
    UpdateScroll(BorderFor(context.theme));
    if (!Faded(*this))
    {
        PaintField(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintField(scratch, context.theme); });
}

void TextField::PaintField(Graphics::Canvas& canvas, const Theme& theme)
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    const int32_t border = BorderFor(theme);
    const Geometry geometry = GeometryFor(border);
    const int32_t width = Bounds().width;
    const Rectangle box{0, 0, width, ControlHeight};
    const bool focused = Focused();

    canvas.FillRoundedRectangle(box, RadiusSmall, theme.sunken);

    if (canvas.Save())
    {
        canvas.ClipTo(Inset(box, border));
        const int32_t origin = geometry.content_left - m_scroll;
        const std::string& text = m_buffer.Text();
        if (focused && m_buffer.HasSelection())
        {
            const int32_t from = origin + PrefixWidth(m_buffer.SelectionBegin());
            const int32_t to = origin + PrefixWidth(m_buffer.SelectionEnd());
            canvas.FillRectangle({from, geometry.text_top, to - from, geometry.line_height},
                                 theme.accent_soft);
        }
        if (!text.empty())
        {
            canvas.DrawText(font, origin, geometry.text_top, text.c_str(), theme.text);
        }
        else if (!m_placeholder.empty())
        {
            canvas.DrawTextEllipsis(font,
                                    {geometry.content_left, geometry.text_top,
                                     geometry.content_width, geometry.line_height},
                                    m_placeholder.c_str(), theme.muted);
        }
        if (focused && (m_caret_lit || ReduceMotion()) && !m_buffer.HasSelection())
        {
            canvas.FillRectangle({origin + PrefixWidth(m_buffer.Caret()), geometry.text_top, 1,
                                  geometry.line_height},
                                 theme.text);
        }
        canvas.Restore();
    }

    // The border and the line inside it go over the text, which runs under them when scrolled.
    const Graphics::Color edge =
        !m_error.empty() ? theme.bad : (focused ? theme.accent : theme.line);
    canvas.StrokeRoundedRectangle(box, RadiusSmall, border, edge);
    if (focused)
    {
        canvas.StrokeRoundedRectangle(Inset(box, border), std::max(0, RadiusSmall - border), 1,
                                      theme.accent);
    }

    if (!m_error.empty())
    {
        canvas.DrawTextEllipsis(font, {0, ControlHeight + MessageGap, width, geometry.line_height},
                                m_error.c_str(), theme.bad);
    }
}

} // namespace FeatherOS::UI
