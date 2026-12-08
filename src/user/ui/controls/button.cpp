#include "button.h"

#include "../art.h"
#include "../fade.h"
#include "../fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeypadEnter = 96;
// A fill or border that is not drawn.
constexpr Graphics::Color None = 0;
constexpr Graphics::Color White = 0xFFFFFFFFU;

struct Look
{
    Graphics::Color fill;
    Graphics::Color border;
    Graphics::Color text;
};

Graphics::Color Brighten(Graphics::Color color)
{
    Graphics::Color result = color & 0xFF000000U;
    for (const int shift : {0, 8, 16})
    {
        const uint32_t channel = (color >> shift) & 0xFFU;
        result |= std::min<uint32_t>(255, (channel * 107 + 50) / 100) << shift;
    }
    return result;
}

// The stylesheet's cascade: `.btn:active` loses to the kind's own background, so a press changes
// only the default kind; the kinds' borders likewise win over `.btn:hover`.
// In a high-contrast theme `line` is the colour of `text`, so a state that fills with `line`
// fills with `text` and draws in `surface` (design 1.6.1).
Look LookOf(const Theme& theme, ButtonKind kind, bool hovered, bool pressed)
{
    const bool inverted = theme.family == Family::HighContrast;
    const Graphics::Color highlight = inverted ? theme.text : theme.line;
    const Graphics::Color on_highlight = inverted ? theme.surface : theme.text;
    switch (kind)
    {
    case ButtonKind::Primary:
        if (hovered)
        {
            return {Brighten(theme.accent), Brighten(theme.accent), Brighten(theme.on_accent)};
        }
        return {theme.accent, theme.accent, theme.on_accent};
    case ButtonKind::Quiet:
        return {hovered ? highlight : None, None, hovered ? on_highlight : theme.text};
    case ButtonKind::Destructive:
        if (hovered)
        {
            return {theme.bad, theme.bad, White};
        }
        return {None, theme.bad, theme.bad};
    case ButtonKind::Default:
        break;
    }
    return {pressed ? highlight : theme.raised, hovered ? theme.muted : theme.line,
            pressed ? on_highlight : theme.text};
}

} // namespace

PushButton::PushButton(std::string_view text, ButtonKind kind)
    : m_text(text), m_kind(kind), m_pointer_down(false), m_key_down(false)
{
    SetRole(Role::Button);
    SetLabel(m_text);
}

const std::string& PushButton::Text() const
{
    return m_text;
}

void PushButton::SetText(std::string_view text)
{
    if (m_text == text)
    {
        return;
    }
    m_text.assign(text);
    SetLabel(m_text);
    Invalidate();
    InvalidateLayout();
}

ButtonKind PushButton::Kind() const
{
    return m_kind;
}

void PushButton::SetKind(ButtonKind kind)
{
    if (m_kind != kind)
    {
        m_kind = kind;
        Invalidate();
    }
}

std::optional<GlyphId> PushButton::Glyph() const
{
    return m_glyph;
}

void PushButton::SetGlyph(GlyphId glyph)
{
    if (m_glyph != glyph)
    {
        m_glyph = glyph;
        Invalidate();
        InvalidateLayout();
    }
}

void PushButton::ClearGlyph()
{
    if (m_glyph.has_value())
    {
        m_glyph.reset();
        Invalidate();
        InvalidateLayout();
    }
}

void PushButton::SetOnActivated(std::function<void()> callback)
{
    m_on_activated = std::move(callback);
}

// The width does not depend on the theme: in a high-contrast theme the 2 px border takes a pixel
// of the padding, so the content stays where it is.
Size PushButton::Measure(int32_t available_width)
{
    int64_t width = int64_t{2} * (Px(PaddingX) + Px(1));
    if (m_glyph.has_value())
    {
        width += Px(GlyphSize) + (m_text.empty() ? 0 : Px(GlyphGap));
    }
    width += m_cache.Width(m_text, TextStyle(TypeRole::Body));
    const int32_t wanted = Saturate(width);
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width),
            Px(ControlHeight)};
}

Rectangle PushButton::HitBounds() const
{
    const Rectangle bounds = Bounds();
    return {bounds.x, bounds.y, bounds.width, std::min(bounds.height, Px(ControlHeight))};
}

bool PushButton::Focusable() const
{
    return true;
}

bool PushButton::ShowsFocusRing() const
{
    return true;
}

int32_t PushButton::FocusRadius() const
{
    return Px(RadiusSmall);
}

bool PushButton::StateAffectsPaint() const
{
    return true;
}

void PushButton::SetDown(bool pointer, bool key)
{
    if (m_pointer_down != pointer || m_key_down != key)
    {
        const bool pressed_changed = m_key_down != key;
        m_pointer_down = pointer;
        m_key_down = key;
        Invalidate();
        if (pressed_changed)
        {
            Notify(SemanticEvent::State);
        }
    }
}

bool PushButton::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= m_key_down ? Mask(State::Pressed) : 0;
    node->actions |= AllowedActions(Mask(Action::Press));
    return true;
}

bool PushButton::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == Action::Press)
    {
        Activate();
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

void PushButton::Activate()
{
    if (m_on_activated && Active())
    {
        const std::function<void()> callback = m_on_activated;
        callback();
    }
}

void PushButton::OnFocus(bool focused)
{
    if (!focused)
    {
        SetDown(m_pointer_down, false);
    }
}

bool PushButton::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
        if (event.button != Button::Left)
        {
            return false;
        }
        SetDown(true, m_key_down);
        return true;
    case PointerKind::Release:
    {
        if (event.button != Button::Left || !m_pointer_down)
        {
            return false;
        }
        SetDown(false, m_key_down);
        const Rectangle bounds = Bounds();
        const bool inside = event.position.x >= 0 && event.position.y >= 0 &&
                            event.position.x < bounds.width && event.position.y < Px(ControlHeight);
        if (inside)
        {
            Activate();
        }
        return true;
    }
    case PointerKind::Cancel:
        SetDown(false, m_key_down);
        return false;
    default:
        return false;
    }
}

bool PushButton::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (event.code == KeyEscape)
    {
        if (event.action == KeyAction::Press && m_key_down)
        {
            SetDown(m_pointer_down, false);
        }
        return false;
    }
    if ((event.modifiers & blockers) != 0 && event.action != KeyAction::Release)
    {
        return false;
    }
    switch (event.code)
    {
    case KeyEnter:
    case KeypadEnter:
        if (event.action == KeyAction::Press)
        {
            Activate();
        }
        return true;
    case KeySpace:
        if (event.action == KeyAction::Press)
        {
            SetDown(m_pointer_down, true);
        }
        else if (event.action == KeyAction::Release && m_key_down)
        {
            SetDown(m_pointer_down, false);
            Activate();
        }
        return true;
    default:
        return false;
    }
}

void PushButton::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintButton(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintButton(scratch, context.theme); });
}

void PushButton::PaintButton(Graphics::Canvas& canvas, const Theme& theme)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    const bool disabled = Faded(*this);
    const Look look = disabled ? Look{theme.sunken, theme.line, theme.muted}
                               : LookOf(theme, m_kind, Hovered(), m_pointer_down || m_key_down);
    const int32_t control_height = Px(ControlHeight);
    const Rectangle box{0, 0, Bounds().width, control_height};
    if ((look.fill & 0xFF000000U) != 0)
    {
        canvas.FillRoundedRectangle(box, Px(RadiusSmall), look.fill);
    }

    const int32_t left = Px(PaddingX) + Px(1);
    int32_t x = left;
    const int32_t right = std::max(left, box.width - left);
    if (canvas.Save())
    {
        canvas.ClipTo({0, 0, right, control_height});
        if (m_glyph.has_value())
        {
            const int32_t glyph = Px(GlyphSize);
            DrawGlyph(canvas, *m_glyph, {x, (control_height - glyph) / 2, glyph, glyph}, look.text);
            x += glyph + (m_text.empty() ? 0 : Px(GlyphGap));
        }
        if (!m_text.empty())
        {
            const int32_t height = FontSetOf(style).LineHeight();
            canvas.DrawLayout(m_cache.Line(m_text, style, right - x),
                              {x, (control_height - height) / 2, right - x, height}, look.text);
        }
        canvas.Restore();
    }

    if ((look.border & 0xFF000000U) != 0)
    {
        canvas.StrokeRoundedRectangle(box, Px(RadiusSmall), BorderWidth(theme), look.border);
    }
}

} // namespace FeatherOS::UI
