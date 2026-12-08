#include "toggle.h"

#include "../art.h"
#include "../fade.h"
#include "../fonts.h"
#include "../window.h"

#include <algorithm>
#include <vector>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;
constexpr uint32_t KnobMs = DurationBaseMs;
constexpr int32_t Thousand = 1000;

uint32_t Mix(uint32_t from, uint32_t to, int32_t milli)
{
    uint32_t result = from & 0xFF000000U;
    for (const int shift : {0, 8, 16})
    {
        const int64_t a = (from >> shift) & 0xFFU;
        const int64_t b = (to >> shift) & 0xFFU;
        const int64_t value = a + ((b - a) * milli + (b >= a ? 500 : -500)) / Thousand;
        result |= static_cast<uint32_t>(std::clamp<int64_t>(value, 0, 255)) << shift;
    }
    return result;
}

// A square or round box in its border colour, filled; the same two colours when checked.
void PaintBox(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box, int32_t radius,
              int32_t border_width, bool checked)
{
    const Graphics::Color border = checked ? theme.accent : theme.muted;
    const Graphics::Color fill = checked ? theme.accent : theme.sunken;
    canvas.FillRoundedRectangle(box, radius, fill);
    canvas.StrokeRoundedRectangle(box, radius, border_width, border);
}

} // namespace

ToggleRow::ToggleRow(Role role, int32_t indicator_width, int32_t indicator_height, int32_t radius)
    : m_indicator_width(indicator_width), m_indicator_height(indicator_height), m_radius(radius),
      m_checked(false), m_pointer_down(false), m_key_down(false)
{
    SetRole(role);
}

const std::string& ToggleRow::Text() const
{
    return m_text;
}

void ToggleRow::SetText(std::string_view text)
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

bool ToggleRow::Checked() const
{
    return m_checked;
}

void ToggleRow::SetCheckedState(bool checked)
{
    if (m_checked != checked)
    {
        m_checked = checked;
        Invalidate();
        Notify(SemanticEvent::State);
    }
}

bool ToggleRow::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= m_checked ? Mask(State::Checked) : 0;
    node->actions |= AllowedActions(Mask(Action::Toggle));
    if (const Widget* group = Parent();
        GetRole() == Role::RadioButton && group != nullptr && group->GetRole() == Role::RadioGroup)
    {
        const RadioGroup* radios = static_cast<const RadioGroup*>(group);
        node->set_size = static_cast<uint32_t>(radios->RadioCount());
        for (size_t index = 0; index < radios->RadioCount(); ++index)
        {
            if (radios->RadioAt(index) == this)
            {
                node->set_index = static_cast<uint32_t>(index + 1);
            }
        }
    }
    return true;
}

bool ToggleRow::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == Action::Toggle)
    {
        Activate();
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

int32_t ToggleRow::RowHeight() const
{
    return std::max(Px(m_indicator_height), FontSetOf(TextStyle(TypeRole::Body)).LineHeight());
}

Size ToggleRow::Measure(int32_t available_width)
{
    int64_t width = Px(m_indicator_width);
    if (!m_text.empty())
    {
        width += Px(LabelGap) + m_cache.Width(m_text, TextStyle(TypeRole::Body));
    }
    const int32_t wanted = Saturate(width);
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width), RowHeight()};
}

Rectangle ToggleRow::HitBounds() const
{
    const Rectangle bounds = Bounds();
    const int32_t hit_height = Px(HitHeight);
    if (bounds.height >= hit_height)
    {
        return bounds;
    }
    const int32_t above = (hit_height - bounds.height) / 2;
    return {bounds.x, bounds.y - above, bounds.width, hit_height};
}

bool ToggleRow::InsideHit(Point position) const
{
    const Rectangle bounds = Bounds();
    const Rectangle hit = HitBounds();
    const int32_t above = bounds.y - hit.y;
    return position.x >= 0 && position.x < bounds.width && position.y >= -above &&
           position.y < -above + hit.height;
}

bool ToggleRow::Focusable() const
{
    return true;
}

bool ToggleRow::ShowsFocusRing() const
{
    return true;
}

int32_t ToggleRow::FocusRadius() const
{
    return Px(m_text.empty() ? m_radius : RadiusSmall);
}

// Nothing in the picture depends on hover, press or focus; the root draws the ring.
bool ToggleRow::StateAffectsPaint() const
{
    return false;
}

void ToggleRow::SetDown(bool pointer, bool key)
{
    m_pointer_down = pointer;
    m_key_down = key;
}

void ToggleRow::OnFocus(bool focused)
{
    if (!focused)
    {
        SetDown(m_pointer_down, false);
    }
}

bool ToggleRow::OnPointer(const PointerEvent& event)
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
        if (InsideHit(event.position) && Active())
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

bool ToggleRow::OnKey(const KeyEvent& event)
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
    if (event.code != KeySpace)
    {
        return false;
    }
    if (event.action == KeyAction::Press)
    {
        SetDown(m_pointer_down, true);
    }
    else if (event.action == KeyAction::Release && m_key_down)
    {
        SetDown(m_pointer_down, false);
        if (Active())
        {
            Activate();
        }
    }
    return true;
}

void ToggleRow::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintRow(canvas, context);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintRow(scratch, context); });
}

void ToggleRow::PaintRow(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const int32_t height = std::max(bounds.height, 0);
    const int32_t indicator_height = Px(m_indicator_height);
    const Rectangle box{0, (height - indicator_height) / 2, Px(m_indicator_width),
                        indicator_height};
    PaintIndicator(canvas, context.theme, box, context.now_ms);
    if (m_text.empty())
    {
        return;
    }
    const Text::Style style = TextStyle(TypeRole::Body);
    const int32_t x = Px(m_indicator_width) + Px(LabelGap);
    const int32_t line = FontSetOf(style).LineHeight();
    const int32_t width = std::max(0, bounds.width - x);
    canvas.DrawLayout(m_cache.Line(m_text, style, width), {x, (height - line) / 2, width, line},
                      context.theme.text);
}

CheckBox::CheckBox(std::string_view text) : ToggleRow(Role::CheckBox, Side, Side, 3)
{
    SetText(text);
}

void CheckBox::SetChecked(bool checked)
{
    SetCheckedState(checked);
}

void CheckBox::SetOnToggled(std::function<void(bool)> callback)
{
    m_on_toggled = std::move(callback);
}

void CheckBox::Activate()
{
    SetCheckedState(!Checked());
    if (m_on_toggled)
    {
        const std::function<void(bool)> callback = m_on_toggled;
        callback(Checked());
    }
}

void CheckBox::PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                              uint64_t)
{
    PaintBox(canvas, theme, box, Px(3), BorderWidth(theme), Checked());
    if (Checked())
    {
        const int32_t glyph = Px(GlyphSize);
        const int32_t inset = (box.width - glyph) / 2;
        DrawGlyph(canvas, GlyphId::Check, {box.x + inset, box.y + inset, glyph, glyph},
                  theme.on_accent);
    }
}

RadioButton::RadioButton(std::string_view text) : ToggleRow(Role::RadioButton, Side, Side, Side / 2)
{
    SetText(text);
}

RadioGroup* RadioButton::Group() const
{
    Widget* parent = Parent();
    return parent != nullptr && parent->GetRole() == Role::RadioGroup
               ? static_cast<RadioGroup*>(parent)
               : nullptr;
}

void RadioButton::SetChecked(bool checked)
{
    if (checked == Checked())
    {
        return;
    }
    RadioGroup* group = Group();
    if (group != nullptr && checked)
    {
        group->Choose(*this, false);
        return;
    }
    SetCheckedState(checked);
    if (group != nullptr)
    {
        group->TabStopMoved();
    }
}

void RadioButton::SetOnSelected(std::function<void()> callback)
{
    m_on_selected = std::move(callback);
}

bool RadioButton::Focusable() const
{
    const RadioGroup* group = Group();
    return group == nullptr || group->TabStop() == this;
}

void RadioButton::Activate()
{
    Select(true);
}

void RadioButton::Select(bool by_user)
{
    const bool changed = !Checked();
    if (RadioGroup* group = Group())
    {
        group->Choose(*this, by_user);
    }
    else
    {
        SetCheckedState(true);
    }
    if (by_user && changed && m_on_selected)
    {
        const std::function<void()> callback = m_on_selected;
        callback();
    }
}

bool RadioButton::OnKey(const KeyEvent& event)
{
    RadioGroup* group = Group();
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (group != nullptr && (event.modifiers & blockers) == 0)
    {
        int32_t direction = 0;
        switch (event.code)
        {
        case KeyLeft:
        case KeyUp:
            direction = -1;
            break;
        case KeyRight:
        case KeyDown:
            direction = 1;
            break;
        default:
            break;
        }
        if (direction != 0)
        {
            if (event.action != KeyAction::Release)
            {
                group->Step(*this, direction);
            }
            return true;
        }
    }
    return ToggleRow::OnKey(event);
}

void RadioButton::PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                                 uint64_t)
{
    PaintBox(canvas, theme, box, box.width / 2, BorderWidth(theme), Checked());
    if (Checked())
    {
        const int32_t dot = Px(DotSize);
        const int32_t inset = (box.width - dot) / 2;
        canvas.FillRoundedRectangle({box.x + inset, box.y + inset, dot, dot}, dot / 2,
                                    theme.on_accent);
    }
}

RadioGroup::RadioGroup(Window& window, Direction direction) : Box(direction), m_window(window)
{
    SetRole(Role::RadioGroup);
    SetPadding({FocusMargin, FocusMargin, FocusMargin, FocusMargin});
}

RadioButton& RadioGroup::AddRadio(std::unique_ptr<RadioButton> radio)
{
    RadioButton& reference = *radio;
    if (reference.Checked() && Selected() < RadioCount())
    {
        reference.SetCheckedState(false);
    }
    Add(std::move(radio));
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        ChildAt(index)->FocusableChanged();
    }
    return reference;
}

bool RadioGroup::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->set_size = static_cast<uint32_t>(RadioCount());
    if (const size_t selected = Selected(); selected < RadioCount())
    {
        node->value = RadioAt(selected)->Text();
    }
    return true;
}

size_t RadioGroup::RadioCount() const
{
    size_t count = 0;
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        count += ChildAt(index)->GetRole() == Role::RadioButton ? 1 : 0;
    }
    return count;
}

RadioButton* RadioGroup::RadioAt(size_t index) const
{
    size_t seen = 0;
    for (size_t child = 0; child < ChildCount(); ++child)
    {
        Widget* widget = ChildAt(child);
        if (widget->GetRole() != Role::RadioButton)
        {
            continue;
        }
        if (seen++ == index)
        {
            return static_cast<RadioButton*>(widget);
        }
    }
    return nullptr;
}

size_t RadioGroup::Selected() const
{
    const size_t count = RadioCount();
    for (size_t index = 0; index < count; ++index)
    {
        if (RadioAt(index)->Checked())
        {
            return index;
        }
    }
    return count;
}

void RadioGroup::SetSelected(size_t index)
{
    RadioButton* radio = RadioAt(index);
    if (radio != nullptr)
    {
        Choose(*radio, false);
        return;
    }
    for (size_t at = 0; at < RadioCount(); ++at)
    {
        RadioAt(at)->SetCheckedState(false);
    }
    TabStopMoved();
}

void RadioGroup::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

RadioButton* RadioGroup::TabStop() const
{
    RadioButton* first = nullptr;
    for (size_t index = 0; index < RadioCount(); ++index)
    {
        RadioButton* radio = RadioAt(index);
        if (!radio->Enabled() || !radio->Visible())
        {
            continue;
        }
        if (radio->Checked())
        {
            return radio;
        }
        if (first == nullptr)
        {
            first = radio;
        }
    }
    return first;
}

// The tab stop moved: keep a focus that sat in the group on the new stop, then tell the window.
// The focus goes first, or the window would repair it onto some other widget.
void RadioGroup::TabStopMoved(RadioButton* focus_to)
{
    bool focus_inside = false;
    for (size_t at = 0; at < RadioCount(); ++at)
    {
        focus_inside = focus_inside || RadioAt(at)->Focused();
    }
    RadioButton* target = focus_to != nullptr ? focus_to : TabStop();
    if (target != nullptr && (focus_to != nullptr || focus_inside) && !target->Focused())
    {
        m_window.SetFocus(target);
    }
    for (size_t at = 0; at < RadioCount(); ++at)
    {
        RadioAt(at)->FocusableChanged();
    }
}

void RadioGroup::Choose(RadioButton& radio, bool by_user)
{
    size_t index = 0;
    for (size_t at = 0; at < RadioCount(); ++at)
    {
        RadioButton* other = RadioAt(at);
        if (other == &radio)
        {
            index = at;
        }
        else
        {
            other->SetCheckedState(false);
        }
    }
    const bool changed = !radio.Checked();
    radio.SetCheckedState(true);
    TabStopMoved(by_user ? &radio : nullptr);
    if (by_user && changed && m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

void RadioGroup::Step(RadioButton& from, int32_t direction)
{
    std::vector<RadioButton*> usable;
    size_t current = 0;
    for (size_t index = 0; index < RadioCount(); ++index)
    {
        RadioButton* radio = RadioAt(index);
        if (radio == &from)
        {
            current = usable.size();
            usable.push_back(radio);
        }
        else if (radio->Enabled() && radio->Visible())
        {
            usable.push_back(radio);
        }
    }
    if (usable.size() < 2)
    {
        return;
    }
    const size_t count = usable.size();
    RadioButton& target =
        *usable[direction > 0 ? (current + 1) % count : (current + count - 1) % count];
    target.Select(true);
}

Switch::Switch(std::string_view text)
    : ToggleRow(Role::Switch, Width, Height, Height / 2), m_retarget(false)
{
    SetText(text);
}

void Switch::SetChecked(bool checked)
{
    if (checked == Checked())
    {
        return;
    }
    SetCheckedState(checked);
    Retarget();
}

void Switch::SetOnToggled(std::function<void(bool)> callback)
{
    m_on_toggled = std::move(callback);
}

void Switch::Retarget()
{
    if (GetRoot() == nullptr || ReduceMotion())
    {
        m_motion.Jump(Checked() ? Thousand : 0);
        m_retarget = false;
        return;
    }
    m_retarget = true;
    Animate();
}

bool Switch::OnAnimate(uint64_t now_ms)
{
    if (m_retarget)
    {
        m_motion.Retarget(Checked() ? Thousand : 0, KnobMs, now_ms, ReduceMotion());
        m_retarget = false;
    }
    Invalidate();
    return m_motion.Running(now_ms);
}

void Switch::Activate()
{
    SetChecked(!Checked());
    if (m_on_toggled)
    {
        const std::function<void(bool)> callback = m_on_toggled;
        callback(Checked());
    }
}

void Switch::PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                            uint64_t now_ms)
{
    const int32_t motion = std::clamp(m_motion.Value(now_ms), 0, Thousand);
    const int32_t height = box.height;
    if (theme.family == Family::HighContrast)
    {
        // `line` is the colour of the knob there: an off switch is an outline instead
        // (design 1.6.1).
        canvas.FillRoundedRectangle(box, height / 2, Mix(theme.surface, theme.accent, motion));
        canvas.StrokeRoundedRectangle(box, height / 2, BorderWidth(theme),
                                      Mix(theme.text, theme.accent, motion));
    }
    else
    {
        canvas.FillRoundedRectangle(box, height / 2, Mix(theme.line, theme.accent, motion));
    }
    const int32_t knob = Px(KnobSize);
    const int32_t travel = (Px(KnobTravel) * motion + Thousand / 2) / Thousand;
    const int32_t inset = (height - knob) / 2;
    canvas.FillRoundedRectangle({box.x + inset + travel, box.y + inset, knob, knob}, knob / 2,
                                Checked() ? theme.on_accent : theme.text);
}

} // namespace FeatherOS::UI
