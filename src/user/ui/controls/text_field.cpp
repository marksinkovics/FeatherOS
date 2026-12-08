#include "text_field.h"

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

constexpr const char Bullet[] = "\xE2\x80\xA2";
constexpr size_t BulletSize = 3;

bool IsLead(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xC0U) != 0x80U;
}

// The characters of `text` before the byte offset `offset`, and the offset after that many.
size_t CharactersBefore(const std::string& text, size_t offset)
{
    size_t count = 0;
    for (size_t index = 0; index < std::min(offset, text.size()); ++index)
    {
        count += IsLead(text[index]) ? 1 : 0;
    }
    return count;
}

size_t OffsetAfter(const std::string& text, size_t characters)
{
    size_t index = 0;
    while (characters > 0 && index < text.size())
    {
        ++index;
        while (index < text.size() && !IsLead(text[index]))
        {
            ++index;
        }
        --characters;
    }
    return index;
}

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

bool TextField::ReplaceText(std::string_view text)
{
    if (!m_buffer.SetText(text))
    {
        return false;
    }
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    return true;
}

bool TextField::SetText(std::string_view text)
{
    if (!ReplaceText(text))
    {
        return false;
    }
    Notify(SemanticEvent::Text);
    NoteComposing();
    return true;
}

void TextField::Wipe()
{
    m_buffer.Wipe();
    m_bullets.clear();
    m_scroll = 0;
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    Notify(SemanticEvent::Text);
    NoteComposing();
}

void TextField::SelectAll()
{
    m_buffer.SelectAll();
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    Notify(SemanticEvent::Caret);
}

void TextField::SetCaret(size_t offset, bool extend)
{
    m_buffer.MoveTo(offset, extend);
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    Notify(SemanticEvent::Caret);
}

void TextField::NoteComposing()
{
    if (m_buffer.Composing() != m_notified_composing)
    {
        m_notified_composing = m_buffer.Composing();
        Notify(SemanticEvent::State);
    }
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
        Notify(SemanticEvent::State);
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
        Notify(SemanticEvent::State);
    }
}

bool TextField::ReadOnly() const
{
    return m_read_only;
}

void TextField::SetReadOnly(bool read_only)
{
    if (m_read_only != read_only)
    {
        m_read_only = read_only;
        Notify(SemanticEvent::State);
    }
}

bool TextField::Protected() const
{
    return m_protected;
}

void TextField::SetProtected(bool protect)
{
    if (m_protected == protect)
    {
        return;
    }
    m_buffer.CommitPreedit();
    m_protected = protect;
    if (protect)
    {
        m_buffer.ReserveLimit();
    }
    UpdateScroll(CurrentBorder());
    InvalidateInside();
    Notify(SemanticEvent::State);
    NoteComposing();
}

void TextField::SetBare(TypeRole role, int32_t height)
{
    m_bare = true;
    m_role = role;
    m_height = std::max(1, height);
    InvalidateLayout();
    Invalidate();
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

int32_t TextField::CurrentBorder() const
{
    const Root* root = GetRoot();
    return root != nullptr ? BorderWidth(root->GetTheme()) : 1;
}

TextField::Geometry TextField::GeometryFor(int32_t border) const
{
    Geometry geometry;
    geometry.border = border;
    geometry.content_left = border + Px(PaddingX);
    geometry.content_width = std::max(0, Bounds().width - 2 * geometry.content_left);
    geometry.line_height = FontSetOf(TextStyle(m_role)).LineHeight();
    geometry.text_top = border + (Px(m_height) - 2 * border - geometry.line_height) / 2;
    return geometry;
}

const std::string& TextField::Shown() const
{
    const std::string& text = m_buffer.DisplayString();
    if (!m_protected)
    {
        return text;
    }
    const size_t characters = CharactersBefore(text, text.size());
    if (m_bullets.size() != characters * BulletSize)
    {
        m_bullets.clear();
        for (size_t index = 0; index < characters; ++index)
        {
            m_bullets.append(Bullet, BulletSize);
        }
    }
    return m_bullets;
}

size_t TextField::ToShown(size_t display_offset) const
{
    return m_protected ? CharactersBefore(m_buffer.DisplayString(), display_offset) * BulletSize
                       : display_offset;
}

size_t TextField::FromShown(size_t shown_offset) const
{
    return m_protected ? OffsetAfter(m_buffer.DisplayString(), shown_offset / BulletSize)
                       : shown_offset;
}

const Text::Layout& TextField::Laid() const
{
    Text::Layout::Options options;
    if (!m_protected)
    {
        m_buffer.Decorations(options.decorations);
    }
    return m_cache.Lay(Shown(), TextStyle(m_role), options);
}

int32_t TextField::PenAt(size_t display_offset) const
{
    return Laid().CaretX({static_cast<uint32_t>(ToShown(display_offset)), false});
}

size_t TextField::OffsetAt(int32_t x) const
{
    return FromShown(Laid().HitTestLine(0, x).offset);
}

// Scrolls the least that shows the caret, never past the text's end and its caret (so the caret
// at the end is whole).
bool TextField::UpdateScroll(int32_t border)
{
    const Geometry geometry = GeometryFor(border);
    int32_t scroll = 0;
    if (geometry.content_width > 0)
    {
        const int32_t caret = PenAt(m_buffer.DisplayCaret());
        const int32_t end = PenAt(m_buffer.DisplayString().size());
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
    return {geometry.content_left - m_scroll + PenAt(m_buffer.DisplayCaret()), geometry.text_top,
            Px(1), geometry.line_height};
}

void TextField::InvalidateInside()
{
    const int32_t border = CurrentBorder();
    Invalidate(Inset({0, 0, Bounds().width, Px(m_height)}, border));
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

TextField::~TextField()
{
    Clipboard::Cancel(this);
}

void TextField::PasteAnswer(const std::string& text)
{
    if (m_read_only)
    {
        return;
    }
    const size_t caret = m_buffer.Caret();
    const size_t anchor = m_buffer.Anchor();
    const bool text_changed = m_buffer.Paste(text);
    Touched(text_changed, m_buffer.Caret() != caret || m_buffer.Anchor() != anchor);
}

void TextField::Touched(bool text_changed, bool selection_moved)
{
    const bool scrolled = UpdateScroll(CurrentBorder());
    if (text_changed || selection_moved || scrolled)
    {
        InvalidateInside();
    }
    RestartBlink();
    if (text_changed)
    {
        Notify(SemanticEvent::Text);
    }
    else if (selection_moved)
    {
        Notify(SemanticEvent::Caret);
    }
    NoteComposing();
    if (text_changed && m_on_changed)
    {
        const std::function<void()> callback = m_on_changed;
        callback();
    }
}

Size TextField::Measure(int32_t available_width)
{
    int32_t height = Px(m_height);
    if (!m_error.empty())
    {
        height += Px(MessageGap) + FontSetOf(TextStyle(TypeRole::Body)).LineHeight();
    }
    return {available_width != Unbounded ? available_width : Px(m_preferred_width), height};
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
    return {bounds.x, bounds.y, bounds.width, std::min(bounds.height, Px(m_height))};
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
        if (m_buffer.CommitPreedit())
        {
            Touched(true, true);
        }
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
        const bool committed = m_buffer.CommitPreedit();
        const Geometry geometry = GeometryFor(CurrentBorder());
        const size_t offset = OffsetAt(event.position.x - geometry.content_left + m_scroll);
        if (event.click_count >= 3)
        {
            m_buffer.SelectAll();
        }
        else if (event.click_count == 2)
        {
            m_protected ? m_buffer.SelectAll() : m_buffer.SelectWordAt(offset);
        }
        else
        {
            m_buffer.MoveTo(offset, (event.modifiers & Mask(Modifier::Shift)) != 0);
        }
        m_dragging = true;
        m_drag_x = event.position.x;
        Touched(committed, true);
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
    const bool committed = m_buffer.CommitPreedit();
    const bool taken = HandleKey(event, committed);
    if (!taken && committed)
    {
        Touched(true, true);
    }
    return taken;
}

bool TextField::HandleKey(const KeyEvent& event, bool committed)
{
    const uint8_t modifiers = event.modifiers & static_cast<uint8_t>(~Mask(Modifier::CapsLock));
    if ((modifiers & (Mask(Modifier::Alt) | Mask(Modifier::Super))) != 0)
    {
        return false;
    }
    const bool shift = (modifiers & Mask(Modifier::Shift)) != 0;
    const bool control = (modifiers & Mask(Modifier::Control)) != 0;
    const size_t caret = m_buffer.Caret();
    const size_t anchor = m_buffer.Anchor();
    bool text_changed = committed;
    switch (event.code)
    {
    case KeyEnter:
    case KeypadEnter:
        if (control)
        {
            return false;
        }
        if (committed)
        {
            Touched(true, true);
        }
        RestartBlink();
        if (event.action == KeyAction::Press && m_on_activated)
        {
            const std::function<void()> callback = m_on_activated;
            callback();
        }
        return true;
    case KeyLeft:
        if (control && m_protected)
        {
            m_buffer.MoveHome(shift);
        }
        else
        {
            control ? m_buffer.MoveWordLeft(shift) : m_buffer.MoveLeft(shift);
        }
        break;
    case KeyRight:
        if (control && m_protected)
        {
            m_buffer.MoveEnd(shift);
        }
        else
        {
            control ? m_buffer.MoveWordRight(shift) : m_buffer.MoveRight(shift);
        }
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
        text_changed = control && !m_protected ? m_buffer.BackspaceWord() : m_buffer.Backspace();
        break;
    case KeyDelete:
        if (m_read_only)
        {
            return false;
        }
        text_changed = control && !m_protected ? m_buffer.DeleteWord() : m_buffer.Delete();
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
        if (m_buffer.HasSelection() && !m_protected)
        {
            Clipboard::Set(m_buffer.Selected());
        }
        break;
    case KeyX:
        if (!control || m_read_only)
        {
            return false;
        }
        if (m_buffer.HasSelection() && !m_protected)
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
    Touched(text_changed, m_buffer.Caret() != caret || m_buffer.Anchor() != anchor);
    return true;
}

bool TextField::OnText(char32_t code_point)
{
    if (m_read_only)
    {
        return false;
    }
    const bool committed = m_buffer.CommitPreedit();
    const bool inserted = m_buffer.Insert(code_point);
    Touched(inserted || committed, inserted || committed);
    return true;
}

bool TextField::OnCommit(std::string_view text)
{
    if (m_read_only || m_protected)
    {
        return false;
    }
    m_buffer.ClearPreedit();
    const bool inserted = m_buffer.Paste(text);
    Touched(inserted, true);
    return true;
}

bool TextField::OnPreedit(const Preedit& preedit)
{
    if (m_read_only || m_protected)
    {
        return false;
    }
    const bool had_selection = m_buffer.HasSelection();
    m_buffer.SetPreedit(preedit);
    Touched(had_selection && !m_buffer.HasSelection(), true);
    return true;
}

void TextField::OnPreeditEnd()
{
    if (m_buffer.CommitPreedit())
    {
        Touched(true, true);
    }
}

bool TextField::TextInput(TextInputInfo* info) const
{
    if (m_read_only || m_protected)
    {
        return false;
    }
    info->purpose = PurposeNormal;
    info->caret = CaretRectangle();
    return true;
}

bool TextField::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    if (node->name.empty())
    {
        node->name = m_placeholder;
    }
    node->description = m_error;
    uint32_t states = 0;
    states |= m_read_only ? Mask(State::ReadOnly) : 0;
    states |= !m_error.empty() ? Mask(State::Invalid) : 0;
    states |= m_protected ? Mask(State::Protected) : 0;
    states |= m_buffer.Composing() ? Mask(State::Composing) : 0;
    node->states |= states;
    const std::string& text = m_buffer.Text();
    if (m_protected)
    {
        node->text_length = static_cast<uint32_t>(CharactersBefore(text, text.size()));
        node->caret = static_cast<uint32_t>(CharactersBefore(text, m_buffer.Caret()));
        node->anchor = static_cast<uint32_t>(CharactersBefore(text, m_buffer.Anchor()));
    }
    else
    {
        node->value = text;
        node->text_length = static_cast<uint32_t>(text.size());
        node->caret = static_cast<uint32_t>(m_buffer.Caret());
        node->anchor = static_cast<uint32_t>(m_buffer.Anchor());
    }
    node->actions |= AllowedActions(Mask(Action::SetSelection) | Mask(Action::ShowMenu) |
                                    (m_read_only ? 0 : Mask(Action::SetText)));
    return true;
}

bool TextField::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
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
        const std::string before = m_buffer.Text();
        if (!ReplaceText(text))
        {
            return false;
        }
        Touched(committed || m_buffer.Text() != before, true);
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
        size_t caret_at = static_cast<uint32_t>(value);
        size_t anchor_at = anchor;
        if (m_protected)
        {
            caret_at = OffsetAfter(m_buffer.Text(), caret_at);
            anchor_at = OffsetAfter(m_buffer.Text(), anchor_at);
        }
        const bool committed = m_buffer.CommitPreedit();
        m_buffer.MoveTo(anchor_at, false);
        m_buffer.MoveTo(caret_at, true);
        Touched(committed, true);
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

Point TextField::ContextPoint() const
{
    const Rectangle caret = CaretRectangle();
    return {caret.x, caret.y + caret.height / 2};
}

void TextField::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    // A theme with another border width moves the content box.
    UpdateScroll(BorderWidth(context.theme));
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
    const Text::Style style = TextStyle(m_role);
    const int32_t border = BorderWidth(theme);
    const int32_t radius = Px(RadiusSmall);
    const Geometry geometry = GeometryFor(border);
    const int32_t width = Bounds().width;
    const Rectangle box{0, 0, width, Px(m_height)};
    const bool focused = Focused();

    if (!m_bare)
    {
        canvas.FillRoundedRectangle(box, radius, theme.sunken);
    }

    if (canvas.Save())
    {
        canvas.ClipTo(Inset(box, border));
        const int32_t origin = geometry.content_left - m_scroll;
        const Text::Layout& layout = Laid();
        if (focused && m_buffer.HasSelection())
        {
            Rectangle selection{0, 0, 0, 0};
            if (layout.SelectionRectangles(ToShown(m_buffer.ToDisplay(m_buffer.SelectionBegin())),
                                           ToShown(m_buffer.ToDisplay(m_buffer.SelectionEnd())),
                                           &selection, 1) == 1)
            {
                canvas.FillRectangle({origin + selection.x, geometry.text_top, selection.width,
                                      geometry.line_height},
                                     theme.accent_soft);
            }
        }
        if (!m_buffer.DisplayString().empty())
        {
            layout.Draw(canvas, {origin, geometry.text_top}, theme.text);
        }
        else if (!m_placeholder.empty())
        {
            canvas.DrawLayout(m_notes.Line(m_placeholder, style, geometry.content_width),
                              {geometry.content_left, geometry.text_top, geometry.content_width,
                               geometry.line_height},
                              theme.muted);
        }
        if (focused && (m_caret_lit || ReduceMotion()) && !m_buffer.HasSelection())
        {
            canvas.FillRectangle({origin + PenAt(m_buffer.DisplayCaret()), geometry.text_top, Px(1),
                                  geometry.line_height},
                                 theme.text);
        }
        canvas.Restore();
    }

    if (m_bare)
    {
        return;
    }
    // The border and the line inside it go over the text, which runs under them when scrolled.
    const Graphics::Color edge =
        !m_error.empty() ? theme.bad : (focused ? theme.accent : theme.line);
    canvas.StrokeRoundedRectangle(box, radius, border, edge);
    if (focused)
    {
        canvas.StrokeRoundedRectangle(Inset(box, border), std::max(0, radius - border), Px(1),
                                      theme.accent);
    }

    if (!m_error.empty())
    {
        canvas.DrawLayout(m_notes.Line(m_error, style, width),
                          {0, Px(m_height) + Px(MessageGap), width, geometry.line_height},
                          theme.bad);
    }
}

} // namespace FeatherOS::UI
