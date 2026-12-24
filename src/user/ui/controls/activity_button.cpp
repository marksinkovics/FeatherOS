#include "activity_button.h"

#include "../art.h"

namespace FeatherOS::UI
{

namespace
{

constexpr uint32_t PlannedAlpha = 110;

} // namespace

ActivityButton::ActivityButton(GlyphId glyph, std::string_view label) : m_glyph(glyph)
{
    SetRole(Role::Button);
    SetLabel(std::string(label));
}

bool ActivityButton::Selected() const
{
    return m_selected;
}

void ActivityButton::SetSelected(bool selected)
{
    if (m_selected != selected)
    {
        m_selected = selected;
        Invalidate();
        Notify(SemanticEvent::State);
    }
}

bool ActivityButton::Planned() const
{
    return m_planned;
}

void ActivityButton::SetPlanned(bool planned)
{
    if (m_planned != planned)
    {
        m_planned = planned;
        FocusableChanged();
        Invalidate();
    }
}

void ActivityButton::SetOnActivated(std::function<void()> callback)
{
    m_on_activated = std::move(callback);
}

Size ActivityButton::Measure(int32_t)
{
    return {Px(Extent), Px(Extent)};
}

void ActivityButton::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const Rectangle bounds = Bounds();
    if (m_selected)
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.raised);
        canvas.FillRectangle({0, 0, Px(BarWidth), bounds.height}, theme.accent);
    }
    else if (Hovered() && !m_planned)
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.raised);
    }
    const int32_t size = Px(GlyphSize);
    Graphics::Color color = m_selected ? theme.text : theme.muted;
    if (m_planned)
    {
        color = Graphics::WithAlpha(theme.muted, PlannedAlpha);
    }
    DrawGlyph(canvas, m_glyph, {(bounds.width - size) / 2, (bounds.height - size) / 2, size, size},
              color);
}

bool ActivityButton::Focusable() const
{
    return !m_planned;
}

bool ActivityButton::ShowsFocusRing() const
{
    return true;
}

bool ActivityButton::StateAffectsPaint() const
{
    return true;
}

bool ActivityButton::OnPointer(const PointerEvent& event)
{
    if (event.button != Button::Left)
    {
        return false;
    }
    if (event.kind == PointerKind::Press)
    {
        m_down = true;
        return true;
    }
    if (event.kind == PointerKind::Release && m_down)
    {
        m_down = false;
        const Rectangle bounds = Bounds();
        if (event.position.x >= 0 && event.position.y >= 0 && event.position.x < bounds.width &&
            event.position.y < bounds.height)
        {
            Activate();
        }
        return true;
    }
    return false;
}

bool ActivityButton::OnKey(const KeyEvent& event)
{
    if (event.action == KeyAction::Press && (event.code == KeyEnter || event.code == KeySpace))
    {
        Activate();
        return true;
    }
    return false;
}

bool ActivityButton::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= m_selected ? Mask(State::Selected) : 0;
    if (!m_planned)
    {
        node->actions |= AllowedActions(Mask(Action::Press));
    }
    return true;
}

bool ActivityButton::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == Action::Press && !m_planned)
    {
        Activate();
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

void ActivityButton::Activate()
{
    if (!m_planned && m_on_activated && Active())
    {
        const std::function<void()> callback = m_on_activated;
        callback();
    }
}

} // namespace FeatherOS::UI
