#include "combo_box.h"

#include "../fade.h"
#include "../fonts.h"
#include "../menu.h"
#include "../window.h"

#include <algorithm>
#include <stdint.h>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeypadEnter = 96;
constexpr uint16_t KeyDown = 108;

} // namespace

ComboBox::ComboBox(Window& window)
    : m_window(window), m_selected(SIZE_MAX), m_minimum_width(0), m_pressed(false),
      m_alive(std::make_shared<bool>(true))
{
    SetRole(Role::Button);
}

size_t ComboBox::AddItem(std::string_view text)
{
    m_items.emplace_back(text);
    Invalidate();
    InvalidateLayout();
    return m_items.size() - 1;
}

size_t ComboBox::ItemCount() const
{
    return m_items.size();
}

const std::string& ComboBox::ItemText(size_t index) const
{
    static const std::string empty;
    return index < m_items.size() ? m_items[index] : empty;
}

size_t ComboBox::Selected() const
{
    return std::min(m_selected, m_items.size());
}

void ComboBox::SetSelected(size_t index)
{
    const size_t next = index < m_items.size() ? index : SIZE_MAX;
    if (next != m_selected)
    {
        m_selected = next;
        Invalidate();
        Notify(SemanticEvent::Selection);
    }
}

void ComboBox::SetMinimumWidth(int32_t width)
{
    m_minimum_width = std::max(width, 0);
    InvalidateLayout();
}

void ComboBox::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

bool ComboBox::Expanded() const
{
    return m_window.MenuOpen() && m_window.MenuAnchorId() == Id();
}

bool ComboBox::Open()
{
    if (m_items.empty() || !Active())
    {
        return false;
    }
    MenuModel model;
    model.SetMinimumWidth(Bounds().width);
    const std::weak_ptr<bool> alive = m_alive;
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        model.AddCheckItem(m_items[index], index == m_selected,
                           [this, alive, index]
                           {
                               if (!alive.expired())
                               {
                                   Choose(index);
                               }
                           });
    }
    if (!m_window.OpenMenu(std::move(model), *this))
    {
        return false;
    }
    if (Menu* menu = m_window.OpenedMenu(); menu != nullptr && m_selected < m_items.size())
    {
        menu->SetActive(m_selected);
    }
    return true;
}

void ComboBox::Choose(size_t index)
{
    if (index >= m_items.size() || index == m_selected)
    {
        return;
    }
    m_selected = index;
    Invalidate();
    Notify(SemanticEvent::Selection);
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

bool ComboBox::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    if (sub == 0)
    {
        node->states |= Mask(State::HasPopup) | (Expanded() ? Mask(State::Expanded) : 0);
        node->actions |= AllowedActions(Mask(Action::Press));
        node->set_size = static_cast<uint32_t>(m_items.size());
        if (Selected() < m_items.size())
        {
            node->value = m_items[Selected()];
        }
    }
    return true;
}

bool ComboBox::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == Action::Press)
    {
        return Open();
    }
    return Widget::Perform(sub, action, value, text);
}

Size ComboBox::Measure(int32_t available_width)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    int64_t widest = 0;
    for (const std::string& item : m_items)
    {
        widest = std::max<int64_t>(widest, m_cache.Width(item, style));
    }
    const int64_t chrome = 2 * (int64_t{Px(PaddingX)} + Px(1)) + Px(ChevronGap) + Px(ChevronSize);
    const int32_t wanted = Saturate(std::max<int64_t>(widest + chrome, Px(m_minimum_width)));
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width),
            Px(ControlHeight)};
}

bool ComboBox::Focusable() const
{
    return !m_items.empty();
}

bool ComboBox::ShowsFocusRing() const
{
    return true;
}

int32_t ComboBox::FocusRadius() const
{
    return Px(RadiusSmall);
}

bool ComboBox::StateAffectsPaint() const
{
    return true;
}

bool ComboBox::OnPointer(const PointerEvent& event)
{
    if (event.button != Button::Left)
    {
        return false;
    }
    switch (event.kind)
    {
    case PointerKind::Press:
        m_pressed = true;
        return true;
    case PointerKind::Release:
    {
        if (!m_pressed)
        {
            return false;
        }
        m_pressed = false;
        const Rectangle bounds = Bounds();
        if (event.position.x >= 0 && event.position.y >= 0 && event.position.x < bounds.width &&
            event.position.y < bounds.height)
        {
            Open();
        }
        return true;
    }
    case PointerKind::Cancel:
        m_pressed = false;
        return false;
    default:
        return false;
    }
}

bool ComboBox::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if ((event.modifiers & blockers) != 0)
    {
        return false;
    }
    switch (event.code)
    {
    case KeyEnter:
    case KeypadEnter:
    case KeySpace:
    case KeyDown:
        if (event.action == KeyAction::Press)
        {
            Open();
        }
        return true;
    default:
        return false;
    }
}

void ComboBox::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintControl(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintControl(scratch, context.theme); });
}

void ComboBox::PaintControl(Graphics::Canvas& canvas, const Theme& theme)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    const bool disabled = Faded(*this);
    const Rectangle bounds = Bounds();
    const int32_t radius = Px(RadiusSmall);
    const Rectangle box{0, 0, bounds.width, bounds.height};
    canvas.FillRoundedRectangle(box, radius, disabled ? theme.sunken : theme.raised);

    const int32_t left = Px(PaddingX) + Px(1);
    const int32_t chevron = Px(ChevronSize);
    const int32_t right = std::max(left, box.width - left - chevron - Px(ChevronGap));
    if (Selected() < m_items.size() && canvas.Save())
    {
        canvas.ClipTo({0, 0, left + right, box.height});
        const int32_t line = FontSetOf(style).LineHeight();
        canvas.DrawLayout(m_cache.Line(m_items[Selected()], style, right),
                          {left, (box.height - line) / 2, right, line},
                          disabled ? theme.muted : theme.text);
        canvas.Restore();
    }

    const int32_t half = chevron / 2;
    const int32_t centre = box.width - left - half;
    const int32_t top = (box.height - half) / 2;
    for (int32_t step = -half; step <= half; ++step)
    {
        canvas.FillRectangle(
            {centre + step - Px(1), top + half - (step < 0 ? -step : step), Px(2), Px(1)},
            theme.muted);
    }
    canvas.StrokeRoundedRectangle(box, radius, BorderWidth(theme),
                                  Hovered() && !disabled ? theme.muted : theme.line);
}

} // namespace FeatherOS::UI
