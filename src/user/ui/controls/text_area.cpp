#include "text_area.h"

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
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyDelete = 111;

int32_t BorderFor(const Theme& theme)
{
    return theme.family == Family::HighContrast ? ContrastBorderWidth : 1;
}

Rectangle Inset(const Rectangle& rectangle, int32_t amount)
{
    return {rectangle.x + amount, rectangle.y + amount, std::max(0, rectangle.width - 2 * amount),
            std::max(0, rectangle.height - 2 * amount)};
}

} // namespace

TextArea::TextArea(Window& window)
    : m_window(window), m_buffer(TextBuffer::AreaLimit, true), m_read_only(false),
      m_role(TypeRole::Body), m_rows(DefaultRows), m_preferred_width(DefaultWidth), m_current(0),
      m_work(0), m_painted(0), m_natural_height(0), m_reveal_after_layout(false), m_upstream(false),
      m_goal_x(-1), m_caret_lit(true), m_blink_timer(0), m_dragging(false), m_drag_root{0, 0},
      m_drag_timer(0)
{
    SetRole(Role::TextArea);
    SetPointerShape(PointerId::Text);
    m_wraps[0].width = WrapWidthFor(DefaultWidth);
}

const std::string& TextArea::Text() const
{
    return m_buffer.Text();
}

const TextBuffer& TextArea::Buffer() const
{
    return m_buffer;
}

bool TextArea::SetText(std::string_view text)
{
    if (!m_buffer.SetText(text))
    {
        return false;
    }
    m_wraps[0].valid = false;
    m_wraps[1].valid = false;
    m_upstream = false;
    m_goal_x = -1;
    Invalidate();
    InvalidateLayout();
    return true;
}

void TextArea::SelectAll()
{
    const Snapshot before = Capture();
    m_buffer.SelectAll();
    m_upstream = false;
    m_goal_x = -1;
    InvalidateAround(before);
}

void TextArea::SetCaret(size_t offset, bool extend)
{
    const Snapshot before = Capture();
    m_buffer.MoveTo(offset, extend);
    m_upstream = false;
    m_goal_x = -1;
    InvalidateAround(before);
    RevealCaret();
}

const std::string& TextArea::Placeholder() const
{
    return m_placeholder;
}

void TextArea::SetPlaceholder(std::string_view placeholder)
{
    if (m_placeholder != placeholder)
    {
        m_placeholder.assign(placeholder);
        Invalidate();
    }
}

bool TextArea::ReadOnly() const
{
    return m_read_only;
}

void TextArea::SetReadOnly(bool read_only)
{
    m_read_only = read_only;
}

TypeRole TextArea::GetTypeRole() const
{
    return m_role;
}

void TextArea::SetTypeRole(TypeRole role)
{
    if (m_role != role)
    {
        m_role = role;
        m_wraps[0].valid = false;
        m_wraps[1].valid = false;
        Invalidate();
        InvalidateLayout();
    }
}

void TextArea::SetRows(int32_t rows)
{
    rows = std::max(1, rows);
    if (m_rows != rows)
    {
        m_rows = rows;
        InvalidateLayout();
    }
}

void TextArea::SetPreferredWidth(int32_t width)
{
    width = std::max(0, width);
    if (m_preferred_width != width)
    {
        m_preferred_width = width;
        InvalidateLayout();
    }
}

void TextArea::SetOnChanged(std::function<void()> callback)
{
    m_on_changed = std::move(callback);
}

const std::vector<size_t>& TextArea::LineStarts() const
{
    EnsureLayout();
    return CurrentWrap().starts;
}

size_t TextArea::LineCount() const
{
    return LineStarts().size();
}

size_t TextArea::LineOf(size_t offset) const
{
    const std::vector<size_t>& starts = LineStarts();
    const auto above = std::upper_bound(starts.begin(), starts.end(), offset);
    return static_cast<size_t>(above - starts.begin()) - 1;
}

uint64_t TextArea::LayoutWork() const
{
    return m_work;
}

uint64_t TextArea::PaintedLines() const
{
    return m_painted;
}

int32_t TextArea::WrapWidth() const
{
    return CurrentWrap().width;
}

size_t TextArea::CaretLine() const
{
    return DisplayLine(m_buffer.Caret(), m_upstream);
}

bool TextArea::CaretLit() const
{
    return m_caret_lit;
}

bool TextArea::Blinking() const
{
    return m_blink_timer != 0;
}

int32_t TextArea::LineHeight() const
{
    return FontOf(m_role).LineHeight();
}

int32_t TextArea::TextInsetX() const
{
    return BorderInset + PaddingX;
}

int32_t TextArea::TextInsetY() const
{
    return BorderInset + PaddingY;
}

int32_t TextArea::WrapWidthFor(int32_t widget_width) const
{
    return std::max(0, Saturate(int64_t{widget_width} - 2 * int64_t{TextInsetX()}));
}

int32_t TextArea::NaturalHeight() const
{
    EnsureLayout();
    return HeightOf(CurrentWrap());
}

int32_t TextArea::HeightOf(const Wrap& wrap) const
{
    const int64_t lines = std::max<int64_t>(static_cast<int64_t>(wrap.starts.size()), m_rows);
    return Saturate(lines * LineHeight() + 2 * int64_t{TextInsetY()});
}

int32_t TextArea::HeightFor(int32_t widget_width) const
{
    Wrap& wrap = WrapAt(WrapWidthFor(widget_width));
    BuildWrap(wrap);
    return HeightOf(wrap);
}

TextArea::Wrap& TextArea::CurrentWrap() const
{
    return m_wraps[m_current];
}

TextArea::Wrap& TextArea::WrapAt(int32_t width) const
{
    for (Wrap& wrap : m_wraps)
    {
        if (wrap.width == width)
        {
            return wrap;
        }
    }
    Wrap& victim = m_wraps[1 - m_current];
    victim.width = width;
    victim.valid = false;
    return victim;
}

namespace
{

// A line exists at `next` when the scan reached a start inside the text, or the text ends with a
// newline that closed the line before it.
bool LineBeginsAt(const std::string& text, size_t next, size_t current)
{
    return next < text.size() || (next == text.size() && next > current && text.back() == '\n');
}

} // namespace

void TextArea::EnsureLayout() const
{
    BuildWrap(CurrentWrap());
}

void TextArea::BuildWrap(Wrap& wrap) const
{
    if (wrap.valid)
    {
        return;
    }
    const std::string& text = m_buffer.Text();
    wrap.starts.clear();
    wrap.starts.push_back(0);
    size_t current = 0;
    for (;;)
    {
        const size_t next = NextLineStart(current, wrap.width);
        if (!LineBeginsAt(text, next, current))
        {
            break;
        }
        wrap.starts.push_back(next);
        current = next;
    }
    wrap.valid = true;
}

// Greedy wrapping. The break goes after the last space of the line; a space that would overflow
// hangs instead of breaking, and a word with no space before it breaks before the character that
// does not fit. The first character of a line always stays, so every line moves forward.
size_t TextArea::NextLineStart(size_t start, int32_t width) const
{
    const std::string& text = m_buffer.Text();
    const Graphics::Font& font = FontOf(m_role);
    int64_t pen = 0;
    size_t at = start;
    size_t after_space = SIZE_MAX;
    while (at < text.size())
    {
        if (text[at] == '\n')
        {
            return at + 1;
        }
        size_t used = 0;
        const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
        const int32_t advance = font.Advance(code_point);
        ++m_work;
        if (pen + advance > width && at > start && code_point != U' ')
        {
            return after_space != SIZE_MAX ? after_space : at;
        }
        pen += advance;
        at += used;
        if (code_point == U' ')
        {
            after_space = at;
        }
    }
    return text.size();
}

size_t TextArea::LineContentEnd(size_t line) const
{
    const std::string& text = m_buffer.Text();
    const std::vector<size_t>& starts = LineStarts();
    const size_t end = line + 1 < starts.size() ? starts[line + 1] : text.size();
    return end > starts[line] && text[end - 1] == '\n' ? end - 1 : end;
}

bool TextArea::LineEndsHard(size_t line) const
{
    const std::string& text = m_buffer.Text();
    const std::vector<size_t>& starts = LineStarts();
    const size_t end = line + 1 < starts.size() ? starts[line + 1] : text.size();
    return end > starts[line] && text[end - 1] == '\n';
}

// Starts again two lines before the edit, since a break depends on the word that overflowed, which
// may lie in the next line, and stops at the first new line start that the old index has too once
// shifted: from there on the lines are the same.
void TextArea::PatchWrap(Wrap& wrap, const TextBuffer::Edit& edit, size_t* first_line,
                         size_t* last_line, bool* count_changed)
{
    const std::string& text = m_buffer.Text();
    const int64_t delta = static_cast<int64_t>(edit.inserted) - static_cast<int64_t>(edit.removed);
    const size_t new_end = edit.begin + edit.inserted;
    const size_t containing =
        static_cast<size_t>(std::upper_bound(wrap.starts.begin(), wrap.starts.end(), edit.begin) -
                            wrap.starts.begin() - 1);
    const size_t first = containing >= 2 ? containing - 2 : 0;
    std::vector<size_t> fresh;
    size_t tail = wrap.starts.size();
    size_t current = wrap.starts[first];
    for (;;)
    {
        const size_t next = NextLineStart(current, wrap.width);
        if (!LineBeginsAt(text, next, current))
        {
            break;
        }
        if (next >= new_end)
        {
            const size_t old_position = static_cast<size_t>(static_cast<int64_t>(next) - delta);
            const auto found =
                std::lower_bound(wrap.starts.begin() + static_cast<std::ptrdiff_t>(first),
                                 wrap.starts.end(), old_position);
            if (found != wrap.starts.end() && *found == old_position)
            {
                tail = static_cast<size_t>(found - wrap.starts.begin());
                break;
            }
        }
        fresh.push_back(next);
        current = next;
    }
    std::vector<size_t> result(wrap.starts.begin(),
                               wrap.starts.begin() + static_cast<std::ptrdiff_t>(first) + 1);
    result.insert(result.end(), fresh.begin(), fresh.end());
    for (size_t index = tail; index < wrap.starts.size(); ++index)
    {
        result.push_back(static_cast<size_t>(static_cast<int64_t>(wrap.starts[index]) + delta));
    }
    *count_changed = result.size() != wrap.starts.size();
    *first_line = first;
    *last_line = std::min(first + fresh.size() + 1, result.size() - 1);
    wrap.starts = std::move(result);
}

int32_t TextArea::WidthOf(size_t from, size_t to) const
{
    const Graphics::Font& font = FontOf(m_role);
    const std::string& text = m_buffer.Text();
    to = std::min(to, text.size());
    int64_t width = 0;
    for (size_t at = from; at < to;)
    {
        size_t used = 0;
        width += font.Advance(Text::DecodeNext(text.data() + at, text.size() - at, &used));
        at += used;
    }
    return Saturate(width);
}

size_t TextArea::OffsetAtX(size_t line, int64_t x, bool* upstream) const
{
    const Graphics::Font& font = FontOf(m_role);
    const std::string& text = m_buffer.Text();
    const size_t end = LineContentEnd(line);
    int64_t pen = 0;
    for (size_t at = LineStarts()[line]; at < end;)
    {
        size_t used = 0;
        const int32_t advance =
            font.Advance(Text::DecodeNext(text.data() + at, text.size() - at, &used));
        if (2 * x < 2 * pen + advance)
        {
            *upstream = false;
            return at;
        }
        pen += advance;
        at += used;
    }
    *upstream = line + 1 < LineStarts().size() && !LineEndsHard(line);
    return end;
}

size_t TextArea::OffsetAtPoint(Point point, bool* upstream) const
{
    EnsureLayout();
    const int64_t row = (int64_t{point.y} - TextInsetY()) / LineHeight();
    const size_t line = point.y < TextInsetY()
                            ? 0
                            : static_cast<size_t>(std::min<int64_t>(
                                  row, static_cast<int64_t>(LineStarts().size()) - 1));
    return OffsetAtX(line, int64_t{point.x} - TextInsetX(), upstream);
}

size_t TextArea::DisplayLine(size_t offset, bool upstream) const
{
    const size_t line = LineOf(offset);
    return upstream && line > 0 && offset == LineStarts()[line] ? line - 1 : line;
}

int32_t TextArea::CaretX() const
{
    return WidthOf(LineStarts()[CaretLine()], m_buffer.Caret());
}

Rectangle TextArea::CaretRectangle() const
{
    const size_t line = CaretLine();
    return {Saturate(int64_t{TextInsetX()} + CaretX()),
            Saturate(int64_t{TextInsetY()} + static_cast<int64_t>(line) * LineHeight()), 1,
            LineHeight()};
}

TextArea::Snapshot TextArea::Capture() const
{
    return {m_buffer.Caret(), m_buffer.Anchor(), m_upstream};
}

void TextArea::InvalidateLines(size_t first, size_t last)
{
    const int32_t height = LineHeight();
    Invalidate({0, Saturate(int64_t{TextInsetY()} + static_cast<int64_t>(first) * height),
                Bounds().width, Saturate(static_cast<int64_t>(last - first + 1) * height)});
}

void TextArea::InvalidateOffsets(size_t first_offset, size_t last_offset)
{
    const size_t first = LineOf(first_offset);
    InvalidateLines(first > 0 ? first - 1 : 0, LineOf(last_offset));
}

void TextArea::InvalidateAround(const Snapshot& before)
{
    const bool had_selection = before.caret != before.anchor;
    if (!had_selection && !m_buffer.HasSelection())
    {
        const size_t old_line = DisplayLine(before.caret, before.upstream);
        InvalidateLines(old_line, old_line);
        const size_t new_line = CaretLine();
        InvalidateLines(new_line, new_line);
        return;
    }
    InvalidateOffsets(std::min({before.caret, before.anchor, m_buffer.Caret(), m_buffer.Anchor()}),
                      std::max({before.caret, before.anchor, m_buffer.Caret(), m_buffer.Anchor()}));
}

void TextArea::InvalidateCaret()
{
    Invalidate(CaretRectangle());
}

// The caret on the first or last line also brings the padding beside it into view, so that Control
// plus Home and End scroll to the very ends.
void TextArea::RevealCaret()
{
    Rectangle area = CaretRectangle();
    const size_t line = CaretLine();
    if (line == 0)
    {
        area.height += area.y;
        area.y = 0;
    }
    if (line + 1 == LineCount())
    {
        area.height += TextInsetY();
    }
    Reveal(area);
}

void TextArea::RestartBlink()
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

void TextArea::CancelBlink()
{
    if (m_blink_timer != 0)
    {
        m_window.CancelTimer(m_blink_timer);
        m_blink_timer = 0;
    }
}

void TextArea::Blink()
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

void TextArea::StopDrag()
{
    m_dragging = false;
    if (m_drag_timer != 0)
    {
        m_window.CancelTimer(m_drag_timer);
        m_drag_timer = 0;
    }
}

// The widget's position in the root, from the bounds of it and its ancestors: a scrolled holder
// moves it, and a drag has to follow the pointer on the screen, not in the text.
Point TextArea::RootOrigin() const
{
    int64_t x = 0;
    int64_t y = 0;
    for (const Widget* widget = this; widget != nullptr; widget = widget->Parent())
    {
        const Rectangle bounds = widget->Bounds();
        x += bounds.x;
        y += bounds.y;
    }
    return {Saturate(x), Saturate(y)};
}

void TextArea::DragTo(Point root_point)
{
    const Point origin = RootOrigin();
    bool upstream = false;
    const size_t offset = OffsetAtPoint(
        {Saturate(int64_t{root_point.x} - origin.x), Saturate(int64_t{root_point.y} - origin.y)},
        &upstream);
    if (offset == m_buffer.Caret() && upstream == m_upstream)
    {
        return;
    }
    const Snapshot before = Capture();
    m_buffer.MoveTo(offset, true);
    m_upstream = upstream;
    m_goal_x = -1;
    InvalidateAround(before);
    RevealCaret();
    RestartBlink();
}

void TextArea::TextEdited()
{
    m_upstream = false;
    if (!CurrentWrap().valid)
    {
        Invalidate();
        InvalidateLayout();
        return;
    }
    size_t first = 0;
    size_t last = 0;
    bool count_changed = false;
    for (size_t index = 0; index < 2; ++index)
    {
        if (!m_wraps[index].valid)
        {
            continue;
        }
        size_t wrap_first = 0;
        size_t wrap_last = 0;
        bool wrap_changed = false;
        PatchWrap(m_wraps[index], m_buffer.LastEdit(), &wrap_first, &wrap_last, &wrap_changed);
        if (index == m_current)
        {
            first = wrap_first;
            last = wrap_last;
            count_changed = wrap_changed;
        }
    }
    if (count_changed)
    {
        const int64_t top = int64_t{TextInsetY()} + static_cast<int64_t>(first) * LineHeight();
        Invalidate({0, Saturate(top), Bounds().width,
                    Saturate(std::max<int64_t>(0, int64_t{Bounds().height} - top))});
    }
    else
    {
        InvalidateLines(first, last);
    }
    const int32_t height = NaturalHeight();
    if (height != m_natural_height)
    {
        m_natural_height = height;
        m_reveal_after_layout = true;
        InvalidateLayout();
    }
}

void TextArea::Touched(bool text_changed, const Snapshot& before)
{
    if (text_changed)
    {
        TextEdited();
    }
    const bool moved = m_buffer.Caret() != before.caret || m_buffer.Anchor() != before.anchor ||
                       m_upstream != before.upstream;
    if (!text_changed && moved)
    {
        InvalidateAround(before);
    }
    if (text_changed || moved)
    {
        RevealCaret();
    }
    RestartBlink();
    if (text_changed && m_on_changed)
    {
        const std::function<void()> callback = m_on_changed;
        callback();
    }
}

bool TextArea::MoveVertically(bool down, bool extend)
{
    EnsureLayout();
    const size_t line = CaretLine();
    const int64_t x = m_goal_x >= 0 ? m_goal_x : CaretX();
    size_t target;
    bool upstream = false;
    if (down)
    {
        target =
            line + 1 < LineStarts().size() ? OffsetAtX(line + 1, x, &upstream) : m_buffer.Size();
    }
    else
    {
        target = line > 0 ? OffsetAtX(line - 1, x, &upstream) : 0;
    }
    m_buffer.MoveTo(target, extend);
    m_upstream = upstream;
    m_goal_x = x;
    return true;
}

Size TextArea::Measure(int32_t available_width)
{
    const int32_t width = available_width != Unbounded ? available_width : m_preferred_width;
    return {width, HeightFor(width)};
}

void TextArea::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t before = CurrentWrap().width;
    const int32_t width = WrapWidthFor(Bounds().width);
    m_current = static_cast<size_t>(&WrapAt(width) - m_wraps);
    const bool resized = before != width;
    if (resized)
    {
        m_upstream = false;
    }
    EnsureLayout();
    m_natural_height = NaturalHeight();
    if (m_reveal_after_layout || (resized && Focused()))
    {
        m_reveal_after_layout = false;
        RevealCaret();
    }
}

bool TextArea::Focusable() const
{
    return true;
}

bool TextArea::ShowsFocusRing() const
{
    return false;
}

bool TextArea::StateAffectsPaint() const
{
    return true;
}

void TextArea::OnFocus(bool focused)
{
    if (focused)
    {
        RestartBlink();
        RevealCaret();
    }
    else
    {
        CancelBlink();
        StopDrag();
        m_caret_lit = true;
    }
}

bool TextArea::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const Snapshot before = Capture();
        bool upstream = false;
        const size_t offset = OffsetAtPoint(event.position, &upstream);
        if (event.click_count >= 3)
        {
            m_buffer.MoveTo(m_buffer.LineStart(offset), false);
            m_buffer.MoveTo(m_buffer.LineEnd(offset), true);
            upstream = false;
        }
        else if (event.click_count == 2)
        {
            m_buffer.SelectWordAt(offset);
            upstream = false;
        }
        else
        {
            m_buffer.MoveTo(offset, (event.modifiers & Mask(Modifier::Shift)) != 0);
        }
        m_upstream = upstream;
        m_goal_x = -1;
        const Point origin = RootOrigin();
        m_drag_root = {Saturate(int64_t{origin.x} + event.position.x),
                       Saturate(int64_t{origin.y} + event.position.y)};
        m_dragging = true;
        if (m_drag_timer == 0)
        {
            m_drag_timer = m_window.AddRepeating(
                AutoScrollMs,
                [this]
                {
                    if (m_dragging)
                    {
                        DragTo(m_drag_root);
                    }
                    else
                    {
                        StopDrag();
                    }
                },
                this);
        }
        Touched(false, before);
        return true;
    }
    case PointerKind::Move:
    {
        if (!m_dragging)
        {
            return false;
        }
        const Point origin = RootOrigin();
        m_drag_root = {Saturate(int64_t{origin.x} + event.position.x),
                       Saturate(int64_t{origin.y} + event.position.y)};
        DragTo(m_drag_root);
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

bool TextArea::OnKey(const KeyEvent& event)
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
    const Snapshot before = Capture();
    bool text_changed = false;
    bool vertical = false;
    switch (event.code)
    {
    case KeyEnter:
    case KeypadEnter:
        if (control || m_read_only)
        {
            return false;
        }
        text_changed = m_buffer.Insert(U'\n');
        break;
    case KeyLeft:
        control ? m_buffer.MoveWordLeft(shift) : m_buffer.MoveLeft(shift);
        m_upstream = false;
        break;
    case KeyRight:
        control ? m_buffer.MoveWordRight(shift) : m_buffer.MoveRight(shift);
        m_upstream = false;
        break;
    case KeyUp:
    case KeyDown:
        vertical = MoveVertically(event.code == KeyDown, shift);
        break;
    case KeyHome:
    case KeyEnd:
    {
        EnsureLayout();
        const size_t line = CaretLine();
        if (control)
        {
            event.code == KeyHome ? m_buffer.MoveToStart(shift) : m_buffer.MoveToEnd(shift);
            m_upstream = false;
        }
        else if (event.code == KeyHome)
        {
            m_buffer.MoveTo(LineStarts()[line], shift);
            m_upstream = false;
        }
        else
        {
            m_buffer.MoveTo(LineContentEnd(line), shift);
            m_upstream = line + 1 < LineStarts().size() && !LineEndsHard(line);
        }
        break;
    }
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
        m_upstream = false;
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
    if (!vertical)
    {
        m_goal_x = -1;
    }
    Touched(text_changed, before);
    return true;
}

bool TextArea::OnText(char32_t code_point)
{
    if (m_read_only)
    {
        return false;
    }
    const Snapshot before = Capture();
    const bool inserted = m_buffer.Insert(code_point);
    m_goal_x = -1;
    Touched(inserted, before);
    return true;
}

void TextArea::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintArea(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintArea(scratch, context.theme); });
}

void TextArea::PaintArea(Graphics::Canvas& canvas, const Theme& theme)
{
    EnsureLayout();
    const Graphics::Font& font = FontOf(m_role);
    const int32_t border = BorderFor(theme);
    const int32_t height = font.LineHeight();
    const Rectangle bounds = Bounds();
    const Rectangle box{0, 0, bounds.width, bounds.height};
    const bool focused = Focused();
    const std::string& text = m_buffer.Text();
    const int32_t left = TextInsetX();

    canvas.FillRoundedRectangle(box, RadiusSmall, theme.sunken);

    if (canvas.Save())
    {
        canvas.ClipTo(Inset(box, border));
        if (text.empty())
        {
            if (!m_placeholder.empty())
            {
                canvas.DrawTextEllipsis(font, {left, TextInsetY(), CurrentWrap().width, height},
                                        m_placeholder.c_str(), theme.muted);
            }
        }
        else
        {
            const Rectangle clip = canvas.Clip();
            const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
            const int64_t clip_bottom = clip_top + clip.height;
            const std::vector<size_t>& starts = CurrentWrap().starts;
            const int64_t count = static_cast<int64_t>(starts.size());
            const int64_t first = std::clamp<int64_t>((clip_top - TextInsetY()) / height, 0, count);
            const int64_t last =
                std::min<int64_t>(count - 1, (clip_bottom - 1 - TextInsetY()) / height);
            const bool selecting = focused && m_buffer.HasSelection();
            for (int64_t index = first; index <= last; ++index)
            {
                ++m_painted;
                const size_t line = static_cast<size_t>(index);
                const size_t start = starts[line];
                const size_t end = LineContentEnd(line);
                const int32_t top = Saturate(int64_t{TextInsetY()} + index * height);
                if (selecting)
                {
                    const size_t next = line + 1 < starts.size() ? starts[line + 1] : text.size();
                    const size_t from = m_buffer.SelectionBegin();
                    const size_t to = m_buffer.SelectionEnd();
                    if (to > start && from < next)
                    {
                        const int32_t x0 = left + WidthOf(start, std::max(from, start));
                        int32_t x1 = left + WidthOf(start, std::min(to, end));
                        if (LineEndsHard(line) && from <= end && to > end)
                        {
                            x1 += font.Advance(U' ');
                        }
                        if (x1 > x0)
                        {
                            canvas.FillRectangle({x0, top, x1 - x0, height}, theme.accent_soft);
                        }
                    }
                }
                if (end > start)
                {
                    const std::string content = text.substr(start, end - start);
                    canvas.DrawText(font, left, top, content.c_str(), theme.text);
                }
            }
        }
        if (focused && (m_caret_lit || ReduceMotion()) && !m_buffer.HasSelection())
        {
            canvas.FillRectangle(CaretRectangle(), theme.text);
        }
        canvas.Restore();
    }

    canvas.StrokeRoundedRectangle(box, RadiusSmall, border, focused ? theme.accent : theme.line);
    if (focused)
    {
        canvas.StrokeRoundedRectangle(Inset(box, border), std::max(0, RadiusSmall - border), 1,
                                      theme.accent);
    }
}

} // namespace FeatherOS::UI
