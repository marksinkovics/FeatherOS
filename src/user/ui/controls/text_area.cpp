#include "text_area.h"

#include "../clipboard.h"
#include "../fade.h"
#include "../fonts.h"
#include "../window.h"
#include "scroll_view.h"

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

Rectangle Inset(const Rectangle& rectangle, int32_t amount)
{
    return {rectangle.x + amount, rectangle.y + amount, std::max(0, rectangle.width - 2 * amount),
            std::max(0, rectangle.height - 2 * amount)};
}

} // namespace

TextArea::TextArea(Window& window)
    : m_window(window), m_buffer(TextBuffer::AreaLimit, true), m_read_only(false),
      m_role(TypeRole::Body), m_rows(DefaultRows), m_preferred_width(DefaultWidth), m_current(0),
      m_painted(0), m_natural_height(0), m_reveal_after_layout(false), m_upstream(false),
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

bool TextArea::ReplaceText(std::string_view text)
{
    if (!m_buffer.SetText(text))
    {
        return false;
    }
    RefreshGutter();
    m_number_visual = 0;
    m_number_logical = 0;
    m_wraps[0].valid = false;
    m_wraps[1].valid = false;
    m_upstream = false;
    m_goal_x = -1;
    Invalidate();
    InvalidateLayout();
    return true;
}

bool TextArea::SetText(std::string_view text)
{
    if (!ReplaceText(text))
    {
        return false;
    }
    Notify(SemanticEvent::Text);
    NoteComposing();
    return true;
}

void TextArea::SelectAll()
{
    const Snapshot before = Capture();
    m_buffer.SelectAll();
    m_upstream = false;
    m_goal_x = -1;
    InvalidateAround(before);
    Notify(SemanticEvent::Caret);
}

void TextArea::SetCaret(size_t offset, bool extend)
{
    const Snapshot before = Capture();
    m_buffer.MoveTo(offset, extend);
    m_upstream = false;
    m_goal_x = -1;
    InvalidateAround(before);
    RevealCaret();
    Notify(SemanticEvent::Caret);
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
        Notify(SemanticEvent::State);
    }
}

bool TextArea::ReadOnly() const
{
    return m_read_only;
}

void TextArea::SetReadOnly(bool read_only)
{
    if (m_read_only != read_only)
    {
        m_read_only = read_only;
        Notify(SemanticEvent::State);
    }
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

void TextArea::SetStyler(Styler styler)
{
    m_styler = std::move(styler);
    Invalidate();
}

bool TextArea::LineNumbers() const
{
    return m_line_numbers;
}

void TextArea::SetLineNumbers(bool shown)
{
    if (m_line_numbers == shown)
    {
        return;
    }
    m_line_numbers = shown;
    RefreshGutter();
    m_number_visual = 0;
    m_number_logical = 0;
    m_upstream = false;
    m_reveal_after_layout = true;
    Invalidate();
    InvalidateLayout();
}

bool TextArea::Wrapping() const
{
    return m_wrapping;
}

void TextArea::SetWrapping(bool wrapping)
{
    if (m_wrapping == wrapping)
    {
        return;
    }
    m_wrapping = wrapping;
    m_upstream = false;
    m_goal_x = -1;
    m_number_visual = 0;
    m_number_logical = 0;
    m_reveal_after_layout = true;
    Invalidate();
    InvalidateLayout();
}

int32_t TextArea::GutterWidth() const
{
    if (m_gutter_digits == 0)
    {
        return 0;
    }
    return Saturate(int64_t{m_gutter_digits} * m_digits.Width("0", TextStyle(m_role)) +
                    Px(GutterGap));
}

bool TextArea::RefreshGutter()
{
    int32_t digits = 0;
    if (m_line_numbers)
    {
        const std::string& text = m_buffer.DisplayString();
        size_t lines = static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
        digits = MinimumGutterDigits;
        for (; lines >= 100; lines /= 10)
        {
            ++digits;
        }
    }
    const bool changed = digits != m_gutter_digits;
    m_gutter_digits = digits;
    return changed;
}

size_t TextArea::LogicalLine(size_t visual) const
{
    EnsureLayout();
    const Text::Flow& flow = CurrentWrap().flow;
    visual = std::min(visual, flow.LineCount());
    size_t line = std::min(m_number_visual, flow.LineCount());
    size_t number = m_number_logical;
    for (; line < visual; ++line)
    {
        number += flow.LineEndsHard(line) ? 1 : 0;
    }
    for (; line > visual; --line)
    {
        number -= flow.LineEndsHard(line - 1) ? 1 : 0;
    }
    m_number_visual = line;
    m_number_logical = number;
    return number;
}

void TextArea::WidenFor(Wrap& wrap, size_t first, size_t last) const
{
    last = std::min(last, wrap.flow.LineCount() - 1);
    for (size_t line = first; line <= last; ++line)
    {
        wrap.widest = std::max(wrap.widest, wrap.flow.LineWidth(line, false));
    }
}

const std::vector<size_t>& TextArea::LineStarts() const
{
    EnsureLayout();
    return CurrentWrap().flow.LineStarts();
}

size_t TextArea::LineCount() const
{
    return LineStarts().size();
}

size_t TextArea::LineOf(size_t offset) const
{
    EnsureLayout();
    return CurrentWrap().flow.LineHolding(offset);
}

uint64_t TextArea::LayoutWork() const
{
    return m_wraps[0].flow.Work() + m_wraps[1].flow.Work();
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
    return DisplayLine(m_buffer.DisplayCaret(), m_upstream);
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
    return FontSetOf(TextStyle(m_role)).LineHeight();
}

int32_t TextArea::BaseInsetX() const
{
    return Px(BorderInset) + Px(PaddingX);
}

int32_t TextArea::TextInsetX() const
{
    return Saturate(int64_t{BaseInsetX()} + GutterWidth());
}

int32_t TextArea::ColumnWidth(int32_t widget_width) const
{
    return std::max(0, Saturate(int64_t{widget_width} - TextInsetX() - BaseInsetX()));
}

int32_t TextArea::TextInsetY() const
{
    return Px(BorderInset) + Px(PaddingY);
}

int32_t TextArea::WrapWidthFor(int32_t widget_width) const
{
    return m_wrapping ? ColumnWidth(widget_width) : Text::Unbounded;
}

int32_t TextArea::NaturalHeight() const
{
    EnsureLayout();
    return HeightOf(CurrentWrap());
}

int32_t TextArea::HeightOf(const Wrap& wrap) const
{
    const int64_t lines = std::max<int64_t>(static_cast<int64_t>(wrap.flow.LineCount()), m_rows);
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
    Wrap& wrap = m_wraps[m_current];
    wrap.flow.Attach(m_buffer.DisplayString());
    return wrap;
}

TextArea::Wrap& TextArea::WrapAt(int32_t width) const
{
    for (Wrap& wrap : m_wraps)
    {
        if (wrap.width == width)
        {
            wrap.flow.Attach(m_buffer.DisplayString());
            return wrap;
        }
    }
    Wrap& victim = m_wraps[1 - m_current];
    victim.width = width;
    victim.valid = false;
    return victim;
}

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
    const Text::Style style = TextStyle(m_role);
    wrap.flow.SetText(m_buffer.DisplayString(), FontSetOf(style), style, wrap.width);
    wrap.valid = true;
    wrap.widest = 0;
    if (wrap.width == Text::Unbounded)
    {
        WidenFor(wrap, 0, wrap.flow.LineCount() - 1);
    }
    m_number_visual = 0;
    m_number_logical = 0;
}

size_t TextArea::LineContentEnd(size_t line) const
{
    EnsureLayout();
    return CurrentWrap().flow.LineEnd(line);
}

bool TextArea::LineEndsHard(size_t line) const
{
    EnsureLayout();
    return CurrentWrap().flow.LineEndsHard(line);
}

size_t TextArea::OffsetAtX(size_t line, int64_t x, bool* upstream) const
{
    EnsureLayout();
    const Text::Caret caret = CurrentWrap().flow.HitTestLine(line, x);
    *upstream = caret.upstream;
    return caret.offset;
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
    EnsureLayout();
    return CurrentWrap().flow.LineOf({static_cast<uint32_t>(offset), upstream});
}

int32_t TextArea::CaretX() const
{
    EnsureLayout();
    return CurrentWrap().flow.CaretX({static_cast<uint32_t>(m_buffer.DisplayCaret()), m_upstream});
}

Rectangle TextArea::CaretRectangle() const
{
    const size_t line = CaretLine();
    return {Saturate(int64_t{TextInsetX()} + CaretX()),
            Saturate(int64_t{TextInsetY()} + static_cast<int64_t>(line) * LineHeight()), Px(1),
            LineHeight()};
}

TextArea::Snapshot TextArea::Capture() const
{
    return {m_buffer.DisplayCaret(), m_buffer.ToDisplay(m_buffer.Anchor()), m_upstream};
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
    const Snapshot now = Capture();
    InvalidateOffsets(std::min({before.caret, before.anchor, now.caret, now.anchor}),
                      std::max({before.caret, before.anchor, now.caret, now.anchor}));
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
    if (m_gutter_digits != 0)
    {
        area.x = std::max(0, area.x - TextInsetX());
        area.width += TextInsetX();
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
    if (offset == m_buffer.DisplayCaret() && upstream == m_upstream)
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
    m_number_visual = 0;
    m_number_logical = 0;
    const bool gutter_changed = RefreshGutter();
    if (!CurrentWrap().valid)
    {
        Invalidate();
        InvalidateLayout();
        return;
    }
    size_t first = 0;
    size_t last = 0;
    bool count_changed = false;
    const int32_t widest_before = CurrentWrap().widest;
    const TextBuffer::Edit& edit = m_buffer.LastEdit();
    for (size_t index = 0; index < 2; ++index)
    {
        if (!m_wraps[index].valid)
        {
            continue;
        }
        size_t wrap_first = 0;
        size_t wrap_last = 0;
        m_wraps[index].flow.Attach(m_buffer.DisplayString());
        const bool wrap_changed = m_wraps[index].flow.Apply(
            m_buffer.DisplayString(), {edit.begin, edit.removed, edit.inserted}, &wrap_first,
            &wrap_last);
        if (m_wraps[index].width == Text::Unbounded)
        {
            WidenFor(m_wraps[index], wrap_first, wrap_last);
        }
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
    if (height != m_natural_height || gutter_changed ||
        (!m_wrapping && CurrentWrap().widest != widest_before))
    {
        m_natural_height = height;
        m_reveal_after_layout = true;
        Invalidate();
        InvalidateLayout();
    }
}

void TextArea::Touched(bool text_changed, const Snapshot& before, bool committed)
{
    if (text_changed)
    {
        TextEdited();
    }
    const Snapshot now = Capture();
    const bool moved =
        now.caret != before.caret || now.anchor != before.anchor || m_upstream != before.upstream;
    if (!text_changed && moved)
    {
        InvalidateAround(before);
    }
    if (text_changed || moved)
    {
        RevealCaret();
    }
    RestartBlink();
    if (text_changed || committed)
    {
        Notify(SemanticEvent::Text);
    }
    else if (moved)
    {
        Notify(SemanticEvent::Caret);
    }
    NoteComposing();
    if ((text_changed || committed) && m_on_changed)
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
        target = line + 1 < LineStarts().size() ? OffsetAtX(line + 1, x, &upstream)
                                                : m_buffer.DisplayString().size();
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
    int32_t width = available_width;
    if (width == Unbounded)
    {
        width = Px(m_preferred_width);
        if (!m_wrapping)
        {
            Wrap& wrap = WrapAt(Text::Unbounded);
            BuildWrap(wrap);
            width = Saturate(int64_t{wrap.widest} + TextInsetX() + BaseInsetX() + Px(1));
        }
    }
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
        m_number_visual = 0;
        m_number_logical = 0;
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

bool TextArea::FramedContent() const
{
    return true;
}

ScrollView* TextArea::Holder() const
{
    Widget* holder = Parent();
    Widget* viewport = holder != nullptr ? holder->Parent() : nullptr;
    Widget* view = viewport != nullptr ? viewport->Parent() : nullptr;
    if (view == nullptr || view->GetRole() != Role::ScrollView)
    {
        return nullptr;
    }
    ScrollView* scroll = static_cast<ScrollView*>(view);
    return scroll->Content() == this ? scroll : nullptr;
}

void TextArea::OnFocus(bool focused)
{
    if (ScrollView* holder = Holder())
    {
        holder->Invalidate();
    }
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
        if (m_buffer.CommitPreedit())
        {
            Touched(false, Capture(), true);
        }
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
        const bool committed = m_buffer.CommitPreedit();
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
        Touched(false, before, committed);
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
    const bool committed = m_buffer.CommitPreedit();
    const bool taken = HandleKey(event, committed);
    if (!taken && committed)
    {
        Touched(false, Capture(), true);
    }
    return taken;
}

bool TextArea::HandleKey(const KeyEvent& event, bool committed)
{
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
        if (const std::optional<std::string> text =
                Clipboard::Ask(this, [this](const std::string& answer) { PasteAnswer(answer); }))
        {
            text_changed = m_buffer.Paste(*text);
        }
        break;
    default:
        return false;
    }
    if (!vertical)
    {
        m_goal_x = -1;
    }
    Touched(text_changed, before, committed);
    return true;
}

TextArea::~TextArea()
{
    Clipboard::Cancel(this);
}

void TextArea::PasteAnswer(const std::string& text)
{
    if (m_read_only)
    {
        return;
    }
    const Snapshot before = Capture();
    const bool text_changed = m_buffer.Paste(text);
    m_goal_x = -1;
    Touched(text_changed, before);
}

bool TextArea::OnText(char32_t code_point)
{
    if (m_read_only)
    {
        return false;
    }
    const bool committed = m_buffer.CommitPreedit();
    const Snapshot before = Capture();
    const bool inserted = m_buffer.Insert(code_point);
    m_goal_x = -1;
    Touched(inserted, before, committed);
    return true;
}

void TextArea::NoteComposing()
{
    if (m_buffer.Composing() != m_notified_composing)
    {
        m_notified_composing = m_buffer.Composing();
        Notify(SemanticEvent::State);
    }
}

void TextArea::PreeditChanged()
{
    RefreshGutter();
    m_number_visual = 0;
    m_number_logical = 0;
    m_wraps[0].valid = false;
    m_wraps[1].valid = false;
    m_upstream = false;
    m_goal_x = -1;
    m_reveal_after_layout = true;
    Invalidate();
    InvalidateLayout();
    RestartBlink();
    NoteComposing();
}

bool TextArea::OnCommit(std::string_view text)
{
    if (m_read_only)
    {
        return false;
    }
    const Snapshot before = Capture();
    const bool composing = m_buffer.Composing();
    m_buffer.ClearPreedit();
    if (composing)
    {
        m_wraps[0].valid = false;
        m_wraps[1].valid = false;
    }
    const bool inserted = m_buffer.Paste(text);
    m_goal_x = -1;
    if (inserted)
    {
        Touched(true, before);
    }
    else if (composing)
    {
        PreeditChanged();
    }
    return true;
}

bool TextArea::OnPreedit(const Preedit& preedit)
{
    if (m_read_only)
    {
        return false;
    }
    const bool had_selection = m_buffer.HasSelection();
    m_buffer.SetPreedit(preedit);
    PreeditChanged();
    if (had_selection && !m_buffer.HasSelection() && m_on_changed)
    {
        const std::function<void()> callback = m_on_changed;
        callback();
    }
    return true;
}

void TextArea::OnPreeditEnd()
{
    if (m_buffer.CommitPreedit())
    {
        Touched(false, Capture(), true);
    }
}

bool TextArea::TextInput(TextInputInfo* info) const
{
    if (m_read_only)
    {
        return false;
    }
    info->purpose = PurposeNormal;
    info->caret = CaretRectangle();
    return true;
}

bool TextArea::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    if (node->name.empty())
    {
        node->name = m_placeholder;
    }
    node->states |= Mask(State::Multiline) | (m_read_only ? Mask(State::ReadOnly) : 0) |
                    (m_buffer.Composing() ? Mask(State::Composing) : 0);
    node->value = m_buffer.Text();
    node->text_length = static_cast<uint32_t>(m_buffer.Size());
    node->caret = static_cast<uint32_t>(m_buffer.Caret());
    node->anchor = static_cast<uint32_t>(m_buffer.Anchor());
    node->actions |= AllowedActions(Mask(Action::SetSelection) | Mask(Action::ShowMenu) |
                                    (m_read_only ? 0 : Mask(Action::SetText)));
    return true;
}

bool TextArea::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub != 0)
    {
        return false;
    }
    if (action == Action::SetText)
    {
        if (m_read_only)
        {
            return false;
        }
        const bool committed = m_buffer.CommitPreedit();
        const Snapshot before = Capture();
        const std::string old = m_buffer.Text();
        if (!ReplaceText(text))
        {
            return false;
        }
        Touched(m_buffer.Text() != old, before, committed);
        return true;
    }
    if (action == Action::SetSelection)
    {
        if (value < 0)
        {
            return false;
        }
        uint32_t anchor = static_cast<uint32_t>(value);
        if (!text.empty() && !ParseDecimal(text, &anchor))
        {
            return false;
        }
        const bool committed = m_buffer.CommitPreedit();
        const Snapshot before = Capture();
        m_buffer.MoveTo(anchor, false);
        m_buffer.MoveTo(static_cast<uint32_t>(value), true);
        m_upstream = false;
        m_goal_x = -1;
        Touched(false, before, committed);
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

Point TextArea::ContextPoint() const
{
    const Rectangle caret = CaretRectangle();
    return {caret.x, caret.y + caret.height / 2};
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

void TextArea::PaintGutter(Graphics::Canvas& canvas, const Theme& theme, int64_t first,
                           int64_t last)
{
    const Text::Style style = TextStyle(m_role);
    const Text::Flow& flow = CurrentWrap().flow;
    const int32_t height = FontSetOf(style).LineHeight();
    const ScrollView* holder = Holder();
    const int32_t left = holder != nullptr ? holder->ViewportRectangle().x : 0;
    const int32_t edge = TextInsetX() - Px(GutterGap) / 2;
    const int32_t digits_right = TextInsetX() - Px(GutterGap);
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    canvas.FillRectangle({left, Saturate(clip_top), edge, clip.height}, theme.sunken);
    canvas.FillRectangle({left + edge, Saturate(clip_top), Px(1), clip.height}, theme.line);
    for (int64_t index = first; index <= last; ++index)
    {
        const size_t line = static_cast<size_t>(index);
        if (line > 0 && !flow.LineEndsHard(line - 1))
        {
            continue;
        }
        const std::string number = std::to_string(LogicalLine(line) + 1);
        const int32_t width = m_notes.Width(number, style);
        const int32_t top = Saturate(int64_t{TextInsetY()} + index * height);
        canvas.DrawLayout(m_notes.Line(number, style, width),
                          {left + digits_right - width, top, width, height}, theme.muted);
    }
}

void TextArea::PaintArea(Graphics::Canvas& canvas, const Theme& theme)
{
    EnsureLayout();
    const Text::Style style = TextStyle(m_role);
    const int32_t border = BorderWidth(theme);
    const int32_t radius = Px(RadiusSmall);
    const int32_t height = FontSetOf(style).LineHeight();
    const Rectangle bounds = Bounds();
    const Rectangle box{0, 0, bounds.width, bounds.height};
    const bool focused = Focused();
    const std::string& text = m_buffer.DisplayString();
    const int32_t left = TextInsetX();
    const ScrollView* holder = Holder();

    if (holder == nullptr)
    {
        canvas.FillRoundedRectangle(box, radius, theme.sunken);
    }

    if (canvas.Save())
    {
        canvas.ClipTo(Inset(holder != nullptr ? holder->ViewportRectangle() : box, border));
        if (text.empty())
        {
            if (!m_placeholder.empty())
            {
                const int32_t width = ColumnWidth(bounds.width);
                canvas.DrawLayout(m_notes.Line(m_placeholder, style, width),
                                  {left, TextInsetY(), width, height}, theme.muted);
            }
            if (m_gutter_digits != 0)
            {
                PaintGutter(canvas, theme, 0, 0);
            }
        }
        else
        {
            const Text::Flow& flow = CurrentWrap().flow;
            const Rectangle clip = canvas.Clip();
            const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
            const int64_t clip_bottom = clip_top + clip.height;
            const int64_t count = static_cast<int64_t>(flow.LineCount());
            const int64_t first = std::clamp<int64_t>((clip_top - TextInsetY()) / height, 0, count);
            const int64_t last =
                std::min<int64_t>(count - 1, (clip_bottom - 1 - TextInsetY()) / height);
            const bool selecting = focused && m_buffer.HasSelection();
            for (int64_t index = first; index <= last; ++index)
            {
                ++m_painted;
                const size_t line = static_cast<size_t>(index);
                const size_t start = flow.LineBegin(line);
                const size_t end = flow.LineEnd(line);
                const int32_t top = Saturate(int64_t{TextInsetY()} + index * height);
                if (selecting)
                {
                    const size_t next = flow.LineStop(line);
                    const size_t from = m_buffer.ToDisplay(m_buffer.SelectionBegin());
                    const size_t to = m_buffer.ToDisplay(m_buffer.SelectionEnd());
                    Rectangle piece{0, 0, 0, 0};
                    if (to > start && from < next &&
                        flow.SelectionRectangles(std::max(from, start), std::min(to, next), &piece,
                                                 1) == 1)
                    {
                        const int32_t x0 = left + piece.x;
                        int32_t x1 = x0 + piece.width;
                        if (flow.LineEndsHard(line) && from <= end && to > end)
                        {
                            x1 += flow.SpaceWidth();
                        }
                        if (x1 > x0)
                        {
                            canvas.FillRectangle({x0, top, x1 - x0, height}, theme.accent_soft);
                        }
                    }
                }
                if (end <= start)
                {
                    continue;
                }
                if (!m_styler)
                {
                    flow.DrawLine(canvas, line, {left, top}, theme.text);
                    continue;
                }
                m_spans.clear();
                m_styler(text, start, end, m_spans);
                m_runs.clear();
                for (const StyleSpan& span : m_spans)
                {
                    m_runs.push_back({span.begin, span.end, ToneColor(theme, span.tone)});
                }
                flow.DrawLineRuns(canvas, line, {left, top}, theme.text, m_runs.data(),
                                  m_runs.size());
            }
            if (m_gutter_digits != 0)
            {
                PaintGutter(canvas, theme, first, last);
            }
        }
        if (focused && (m_caret_lit || ReduceMotion()) && !m_buffer.HasSelection())
        {
            canvas.FillRectangle(CaretRectangle(), theme.text);
        }
        canvas.Restore();
    }

    if (holder != nullptr)
    {
        return;
    }
    canvas.StrokeRoundedRectangle(box, radius, border, focused ? theme.accent : theme.line);
    if (focused)
    {
        canvas.StrokeRoundedRectangle(Inset(box, border), std::max(0, radius - border), Px(1),
                                      theme.accent);
    }
}

} // namespace FeatherOS::UI
