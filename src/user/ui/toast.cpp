#include "toast.h"
#include "controls/button.h"

#include "art.h"
#include "window.h"

#include "../graphics/nine_slice.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr int32_t Thousand = 1000;
constexpr uint16_t KeypadEnter = 96;

// The 26x24 button at a toast's right: a quiet button with the close glyph, `line` under the
// pointer (`text`, with the glyph in `surface`, in a high-contrast theme: design 1.6.1).
class ToastClose final : public Widget
{
public:
    explicit ToastClose(std::function<void()> activated) : m_activated(std::move(activated))
    {
        SetRole(Role::Button);
        SetLabel("Dismiss");
    }

    Size Measure(int32_t) override
    {
        return {Px(ToastView::CloseWidth), Px(ToastView::CloseHeight)};
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        const Theme& theme = context.theme;
        const Rectangle bounds = Bounds();
        const bool inverted = theme.family == Family::HighContrast;
        const bool lit = Hovered() || m_key_down;
        if (lit)
        {
            canvas.FillRoundedRectangle({0, 0, bounds.width, bounds.height}, Px(RadiusSmall),
                                        inverted ? theme.text : theme.line);
        }
        const int32_t size = Px(ToastView::CloseGlyphSize);
        DrawGlyph(canvas, GlyphId::Close,
                  {(bounds.width - size) / 2, (bounds.height - size) / 2, size, size},
                  lit && inverted ? theme.surface : theme.text);
    }

    bool Focusable() const override
    {
        return true;
    }

    bool ShowsFocusRing() const override
    {
        return true;
    }

    int32_t FocusRadius() const override
    {
        return Px(RadiusSmall);
    }

    bool StateAffectsPaint() const override
    {
        return true;
    }

    bool OnPointer(const PointerEvent& event) override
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
        if (event.kind == PointerKind::Cancel)
        {
            m_down = false;
            return false;
        }
        if (event.kind != PointerKind::Release || !m_down)
        {
            return false;
        }
        m_down = false;
        const Rectangle bounds = Bounds();
        if (event.position.x >= 0 && event.position.y >= 0 && event.position.x < bounds.width &&
            event.position.y < bounds.height)
        {
            Activate();
        }
        return true;
    }

    bool OnKey(const KeyEvent& event) override
    {
        const uint8_t blockers =
            Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
        if (event.code == KeyEscape ||
            ((event.modifiers & blockers) != 0 && event.action != KeyAction::Release))
        {
            return false;
        }
        if (event.code == KeyEnter || event.code == KeypadEnter)
        {
            if (event.action == KeyAction::Press)
            {
                Activate();
            }
            return true;
        }
        if (event.code != KeySpace)
        {
            return false;
        }
        if (event.action == KeyAction::Press)
        {
            m_key_down = true;
            Invalidate();
        }
        else if (event.action == KeyAction::Release && m_key_down)
        {
            m_key_down = false;
            Invalidate();
            Activate();
        }
        return true;
    }

    void OnFocus(bool focused) override
    {
        if (!focused && m_key_down)
        {
            m_key_down = false;
            Invalidate();
        }
    }

private:
    void Activate()
    {
        if (m_activated)
        {
            const std::function<void()> callback = m_activated;
            callback();
        }
    }

    std::function<void()> m_activated;
    bool m_down = false;
    bool m_key_down = false;
};

// The box's body: a left press and release on it is the toast's own press.
class ToastCatcher final : public Widget
{
public:
    explicit ToastCatcher(std::function<void()>& pressed) : m_pressed(pressed) {}

    bool OnPointer(const PointerEvent& event) override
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
        if (event.kind == PointerKind::Cancel)
        {
            m_down = false;
            return false;
        }
        if (event.kind != PointerKind::Release || !m_down)
        {
            return false;
        }
        m_down = false;
        const Rectangle bounds = Bounds();
        if (m_pressed && event.position.x >= 0 && event.position.y >= 0 &&
            event.position.x < bounds.width && event.position.y < bounds.height)
        {
            const std::function<void()> callback = m_pressed;
            callback();
        }
        return true;
    }

private:
    std::function<void()>& m_pressed;
    bool m_down = false;
};

} // namespace

ToastView::ToastView(GlyphId glyph, std::string_view title, std::string_view body)
    : m_above(nullptr), m_box{0, 0, 0, 0}, m_phase(Phase::Shown)
{
    SetRole(Role::Toast);
    SetLabel(std::string(title));
    auto catcher = std::make_unique<ToastCatcher>(m_on_press);
    m_catcher = catcher.get();
    Add(std::move(catcher));
    auto icon = std::make_unique<GlyphView>(glyph, GlyphSize, Tone::Accent);
    m_glyph = icon.get();
    Add(std::move(icon));
    auto heading = std::make_unique<UI::Label>(title, TypeRole::Body, Tone::Text);
    heading->SetWrapping(true);
    m_title = heading.get();
    Add(std::move(heading));
    auto text = std::make_unique<UI::Label>(body, TypeRole::Body, Tone::Muted);
    text->SetWrapping(true);
    text->SetVisible(!body.empty());
    m_body = text.get();
    Add(std::move(text));
    auto close = std::make_unique<ToastClose>(
        [this]
        {
            if (m_on_close)
            {
                const std::function<void()> callback = m_on_close;
                callback();
            }
        });
    m_close = close.get();
    Add(std::move(close));
}

const std::string& ToastView::Title() const
{
    return m_title->Text();
}

const std::string& ToastView::Body() const
{
    return m_body->Text();
}

Widget& ToastView::CloseButton() const
{
    return *m_close;
}

void ToastView::SetAction(std::string_view text, std::function<void()> callback)
{
    auto button = std::make_unique<PushButton>(text);
    button->SetOnActivated(std::move(callback));
    m_action = button.get();
    Add(std::move(button));
}

Widget* ToastView::ActionButton() const
{
    return m_action;
}

void ToastView::SetAbove(const ToastView* above)
{
    m_above = above;
    InvalidateLayout();
}

const ToastView* ToastView::Above() const
{
    return m_above;
}

Rectangle ToastView::Box() const
{
    return m_box;
}

void ToastView::SetOnClose(std::function<void()> callback)
{
    m_on_close = std::move(callback);
}

void ToastView::SetOnPress(std::function<void()> callback)
{
    m_on_press = std::move(callback);
}

void ToastView::SetOnGone(std::function<void()> callback)
{
    m_on_gone = std::move(callback);
}

void ToastView::Enter()
{
    if (ReduceMotion())
    {
        m_phase = Phase::Shown;
        return;
    }
    m_phase = Phase::EnterWaiting;
    Animate();
}

bool ToastView::Leave()
{
    if (Leaving())
    {
        return false;
    }
    if (ReduceMotion())
    {
        return true;
    }
    m_phase = Phase::LeaveWaiting;
    Animate();
    return false;
}

bool ToastView::Leaving() const
{
    return m_phase == Phase::LeaveWaiting || m_phase == Phase::Leaving;
}

// Everything the box or its shadow, at any point of the motion, can touch.
Rectangle ToastView::DamageArea(const Rectangle& box) const
{
    const ShadowSpec& spec = ShadowSpecAt(ShadowRole::Notification, Scale());
    Rectangle area = Graphics::ShadowBounds(box, spec.offset_y, spec.blur);
    area.width = Saturate(int64_t{area.width} + Px(InShift));
    return area;
}

void ToastView::SetSecondAction(std::string_view text, std::function<void()> callback)
{
    auto button = std::make_unique<PushButton>(text);
    button->SetOnActivated(std::move(callback));
    m_second = button.get();
    Add(std::move(button));
}

Widget* ToastView::SecondActionButton() const
{
    return m_second;
}

void ToastView::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t inset = Px(1) + Px(Padding);
    const int32_t width = std::min(Px(Width), std::max(0, bounds.width - 2 * Px(EdgeMargin)));
    const int32_t text_width =
        std::max(0, width - 2 * inset - Px(GlyphSize) - Px(CloseWidth) - 2 * Px(Gap));
    const Size title = m_title->Measure(text_width);
    const Size body = m_body->Visible() ? m_body->Measure(text_width) : Size{0, 0};
    const Size action = m_action != nullptr ? m_action->Measure(text_width) : Size{0, 0};
    const int32_t above_action = Saturate(int64_t{title.height} + body.height);
    const int32_t column = m_action != nullptr
                               ? Saturate(int64_t{above_action} + Px(Gap) + action.height)
                               : above_action;
    const int32_t content = std::max({Px(GlyphSize), column, Px(CloseHeight)});
    const int32_t top =
        m_above != nullptr
            ? Saturate(int64_t{m_above->Box().y} + m_above->Box().height + Px(Spacing))
            : Px(EdgeMargin);
    const Rectangle box{bounds.width - Px(EdgeMargin) - width, top, width,
                        Saturate(int64_t{content} + int64_t{2} * inset)};
    if (box.x != m_box.x || box.y != m_box.y || box.width != m_box.width ||
        box.height != m_box.height)
    {
        Invalidate(DamageArea(m_box));
        Invalidate(DamageArea(box));
        m_box = box;
    }
    const int32_t left = box.x + inset;
    const int32_t y = box.y + inset;
    m_catcher->Arrange(box);
    m_glyph->Arrange({left, y, Px(GlyphSize), Px(GlyphSize)});
    m_title->Arrange({left + Px(GlyphSize) + Px(Gap), y, text_width, title.height});
    m_body->Arrange({left + Px(GlyphSize) + Px(Gap), y + title.height, text_width, body.height});
    m_close->Arrange(
        {box.x + box.width - inset - Px(CloseWidth), y, Px(CloseWidth), Px(CloseHeight)});
    if (m_action != nullptr)
    {
        const int32_t x = left + Px(GlyphSize) + Px(Gap);
        const int32_t first = std::min(action.width, text_width);
        m_action->Arrange({x, y + above_action + Px(Gap), first, action.height});
        if (m_second != nullptr)
        {
            const int32_t room = std::max(0, text_width - first - Px(Gap));
            m_second->Arrange({x + first + Px(Gap), y + above_action + Px(Gap),
                               std::min(m_second->Measure(room).width, room), action.height});
        }
    }
}

void ToastView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const ShadowSpec& spec = ShadowSpecAt(ShadowRole::Notification, Scale());
    canvas.DrawNineSlice(ShadowFor(ShadowRole::Notification, Scale()),
                         Graphics::ShadowBounds(m_box, spec.offset_y, spec.blur), theme.shadow,
                         false);
    canvas.FillRoundedRectangle(m_box, Px(RadiusMedium), theme.raised);
    canvas.StrokeRoundedRectangle(m_box, Px(RadiusMedium), BorderWidth(theme), theme.line);
}

bool ToastView::StateAffectsPaint() const
{
    return false;
}

Rectangle ToastView::HitBounds() const
{
    return m_box;
}

bool ToastView::OnAnimate(uint64_t now_ms)
{
    switch (m_phase)
    {
    case Phase::EnterWaiting:
        m_animation = Animation(0, Thousand, InMs, now_ms, ReduceMotion());
        m_phase = Phase::Entering;
        break;
    case Phase::LeaveWaiting:
        m_animation = Animation(0, Thousand, OutMs, now_ms, ReduceMotion());
        m_phase = Phase::Leaving;
        break;
    case Phase::Entering:
    case Phase::Leaving:
        break;
    case Phase::Shown:
        return false;
    }
    Invalidate(DamageArea(m_box));
    if (m_animation.Running(now_ms))
    {
        return true;
    }
    if (m_phase == Phase::Entering)
    {
        m_phase = Phase::Shown;
    }
    else if (m_on_gone)
    {
        const std::function<void()> callback = m_on_gone;
        callback();
    }
    return false;
}

bool ToastView::LayerTransition(uint64_t now_ms, uint8_t* opacity, Point* offset) const
{
    int32_t progress = 0;
    switch (m_phase)
    {
    case Phase::Shown:
    case Phase::LeaveWaiting:
        return false;
    case Phase::EnterWaiting:
        *opacity = 0;
        *offset = {Px(InShift), 0};
        return true;
    case Phase::Entering:
        progress = m_animation.Value(now_ms);
        if (progress >= Thousand)
        {
            return false;
        }
        *opacity = static_cast<uint8_t>((progress * 255 + 500) / Thousand);
        *offset = {Px(InShift) - (Px(InShift) * progress + 500) / Thousand, 0};
        return true;
    case Phase::Leaving:
        progress = std::min(m_animation.Value(now_ms), Thousand);
        *opacity = static_cast<uint8_t>(255 - (progress * 255 + 500) / Thousand);
        *offset = {(Px(OutShift) * progress + 500) / Thousand, 0};
        return true;
    }
    return false;
}

ToastStack::ToastStack(Window& window) : m_window(window) {}

void ToastStack::Show(GlyphId glyph, const std::string& title, const std::string& body)
{
    for (;;)
    {
        const auto staying =
            std::count_if(m_toasts.begin(), m_toasts.end(),
                          [](const ToastView* toast) { return !toast->Leaving(); });
        if (static_cast<size_t>(staying) < MaximumToasts)
        {
            break;
        }
        const auto oldest = std::find_if(m_toasts.begin(), m_toasts.end(),
                                         [](const ToastView* toast) { return !toast->Leaving(); });
        ToastView* gone = *oldest;
        Dismiss(gone);
        // Without motion the oldest is already out of the list; with it, it still counts as
        // leaving, so the loop ends either way.
    }
    auto view = std::make_unique<ToastView>(glyph, title, body);
    view->SetAbove(m_toasts.empty() ? nullptr : m_toasts.back());
    ToastView* toast = view.get();
    toast->SetOnClose([this, toast] { Dismiss(toast); });
    toast->SetOnGone([this, toast] { Remove(toast); });
    m_window.AddLayer(std::move(view), {});
    m_toasts.push_back(toast);
    toast->Enter();
    m_window.AddTimer(LifetimeMs, [this, toast] { Dismiss(toast); }, toast);
}

size_t ToastStack::Count() const
{
    return m_toasts.size();
}

ToastView* ToastStack::At(size_t index) const
{
    return index < m_toasts.size() ? m_toasts[index] : nullptr;
}

void ToastStack::Dismiss(ToastView* toast)
{
    if (std::find(m_toasts.begin(), m_toasts.end(), toast) == m_toasts.end())
    {
        return;
    }
    if (toast->Leave())
    {
        Remove(toast);
    }
}

void ToastStack::Remove(ToastView* toast)
{
    const auto found = std::find(m_toasts.begin(), m_toasts.end(), toast);
    if (found == m_toasts.end())
    {
        return;
    }
    const auto next = m_toasts.erase(found);
    if (next != m_toasts.end())
    {
        (*next)->SetAbove(toast->Above());
    }
    m_window.RemoveLayer(*toast);
}

} // namespace FeatherOS::UI
