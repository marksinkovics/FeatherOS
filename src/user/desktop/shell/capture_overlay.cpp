#include "user/desktop/shell/capture_overlay.h"

#include "user/desktop/wire/messages.h"
#include "user/graphics/canvas.h"
#include "user/ui/fonts.h"
#include "user/ui/root.h"
#include "user/ui/widget.h"

#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeySpace = 57;

} // namespace

CaptureSelection::CaptureSelection(const Windows& windows, UI::Size output)
    : m_windows(windows), m_output(output)
{
}

bool CaptureSelection::PickingWindow() const
{
    return m_picking;
}

void CaptureSelection::ToggleMode()
{
    m_picking = !m_picking;
    m_pressed = false;
}

UI::Point CaptureSelection::Within(UI::Point at) const
{
    return {std::clamp(at.x, 0, m_output.width), std::clamp(at.y, 0, m_output.height)};
}

void CaptureSelection::Move(UI::Point at)
{
    m_at = Within(at);
    m_inside = true;
}

void CaptureSelection::Press(UI::Point at)
{
    Move(at);
    m_from = m_at;
    m_pressed = true;
}

void CaptureSelection::Cancel()
{
    m_pressed = false;
}

std::string CaptureSelection::Release(UI::Point at, bool no_shadow)
{
    Move(at);
    if (!m_pressed)
    {
        return {};
    }
    char text[64] = {};
    if (m_picking)
    {
        if (const uint32_t window = Picked(); window != 0)
        {
            snprintf(text, sizeof(text), "window %u%s", window, no_shadow ? " noshadow" : "");
        }
    }
    else if (const UI::Rectangle area = Area(); area.width > 0 && area.height > 0)
    {
        snprintf(text, sizeof(text), "rect %d %d %d %d", area.x, area.y, area.width, area.height);
    }
    m_pressed = false;
    return text;
}

uint32_t CaptureSelection::Picked() const
{
    if (!m_inside)
    {
        return 0;
    }
    uint32_t picked = 0;
    uint32_t order = UINT32_MAX;
    for (const auto& [id, window] : m_windows)
    {
        if ((window.flags & Wire::ShellWindowVisible) == 0 ||
            (window.flags & Wire::ShellWindowMinimized) != 0 || window.order > order)
        {
            continue;
        }
        if (m_at.x >= window.x && m_at.y >= window.y && m_at.x - window.x < window.width &&
            m_at.y - window.y < window.height)
        {
            picked = id;
            order = window.order;
        }
    }
    return picked;
}

UI::Rectangle CaptureSelection::Area() const
{
    if (m_picking)
    {
        const auto found = m_windows.find(Picked());
        if (found == m_windows.end())
        {
            return {0, 0, 0, 0};
        }
        const Wire::ShellWindow& window = found->second;
        const int32_t left = std::max(window.x, 0);
        const int32_t top = std::max(window.y, 0);
        return {left, top, std::min(window.x + window.width, m_output.width) - left,
                std::min(window.y + window.height, m_output.height) - top};
    }
    if (!m_pressed)
    {
        return {0, 0, 0, 0};
    }
    // A capture takes no side above a buffer's.
    constexpr int32_t Side = static_cast<int32_t>(Wire::MaxBufferSide);
    const int32_t width = std::min(abs(m_at.x - m_from.x), Side);
    const int32_t height = std::min(abs(m_at.y - m_from.y), Side);
    return {m_at.x < m_from.x ? m_from.x - width : m_from.x,
            m_at.y < m_from.y ? m_from.y - height : m_from.y, width, height};
}

class CaptureView final : public UI::Widget
{
public:
    CaptureView(const CaptureSelection::Windows& windows, UI::Size output,
                std::function<void()> cancel, std::function<void(const std::string&)> choose)
        : m_selection(windows, output), m_cancel(std::move(cancel)), m_choose(std::move(choose))
    {
        SetLabel("Screenshot selection");
        SetPointerShape(UI::PointerId::Precise);
    }

    void Changed()
    {
        const UI::Rectangle damage = Drawn();
        Invalidate(m_drawn);
        Invalidate(damage);
        m_drawn = damage;
    }

    bool Focusable() const override
    {
        return true;
    }

    bool ShowsFocusRing() const override
    {
        return false;
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        switch (event.kind)
        {
        case UI::PointerKind::Enter:
        case UI::PointerKind::Move:
            m_selection.Move(event.position);
            break;
        case UI::PointerKind::Press:
            if (event.button == UI::Button::Left)
            {
                m_selection.Press(event.position);
            }
            break;
        case UI::PointerKind::Release:
            if (event.button == UI::Button::Left)
            {
                const std::string chosen = m_selection.Release(
                    event.position, (event.modifiers & UI::Mask(UI::Modifier::Alt)) != 0);
                if (!chosen.empty())
                {
                    m_choose(chosen);
                    return true;
                }
            }
            break;
        case UI::PointerKind::Cancel:
            m_selection.Cancel();
            break;
        default:
            return true;
        }
        Changed();
        return true;
    }

    bool OnKey(const UI::KeyEvent& event) override
    {
        if (event.action == UI::KeyAction::Press && event.code == KeyEscape)
        {
            m_cancel();
        }
        else if (event.action == UI::KeyAction::Press && event.code == KeySpace)
        {
            m_selection.ToggleMode();
            SetPointerShape(m_selection.PickingWindow() ? UI::PointerId::Link
                                                        : UI::PointerId::Precise);
            Changed();
        }
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Rectangle area = m_selection.Area();
        if (area.width <= 0 || area.height <= 0)
        {
            return;
        }
        canvas.FillRectangle({area.x, area.y, area.width, area.height},
                             Graphics::WithAlpha(context.theme.accent, 0x40));
        canvas.StrokeRoundedRectangle({area.x, area.y, area.width, area.height}, 0, Px(1),
                                      context.theme.accent);
        if (m_selection.PickingWindow())
        {
            return;
        }
        const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body, Scale());
        const std::string text = SizeText(area);
        const UI::Rectangle label = Label(area);
        canvas.FillRoundedRectangle({label.x, label.y, label.width, label.height}, Px(4),
                                    context.theme.surface);
        canvas.DrawText(font, label.x + (label.width - font.MeasureText(text.c_str())) / 2,
                        label.y + (label.height - font.LineHeight()) / 2, text.c_str(),
                        context.theme.text);
    }

private:
    static std::string SizeText(const UI::Rectangle& area)
    {
        char text[32] = {};
        snprintf(text, sizeof(text), "%d \xC3\x97 %d", area.width, area.height);
        return text;
    }

    // Below the selection's right end, and inside the screen.
    UI::Rectangle Label(const UI::Rectangle& area) const
    {
        const int32_t width = Px(96);
        const int32_t height = Px(24);
        const UI::Rectangle bounds = Bounds();
        return {std::clamp(area.x + area.width - width, 0, std::max(bounds.width - width, 0)),
                std::clamp(area.y + area.height + Px(6), 0, std::max(bounds.height - height, 0)),
                width, height};
    }

    // What Paint covers now: the area and the label.
    UI::Rectangle Drawn() const
    {
        const UI::Rectangle area = m_selection.Area();
        if (area.width <= 0 || area.height <= 0 || m_selection.PickingWindow())
        {
            return area;
        }
        const UI::Rectangle label = Label(area);
        const int32_t left = std::min(area.x, label.x);
        const int32_t top = std::min(area.y, label.y);
        return {left, top, std::max(area.x + area.width, label.x + label.width) - left,
                std::max(area.y + area.height, label.y + label.height) - top};
    }

    CaptureSelection m_selection;
    std::function<void()> m_cancel;
    std::function<void(const std::string&)> m_choose;
    UI::Rectangle m_drawn{0, 0, 0, 0};
};

CaptureOverlay::CaptureOverlay(const CaptureSelection::Windows& windows, Hooks hooks)
    : m_windows(windows), m_hooks(std::move(hooks))
{
}

bool CaptureOverlay::IsOpen() const
{
    return m_window != nullptr;
}

bool CaptureOverlay::Open(UI::Size output)
{
    if (m_window != nullptr)
    {
        return false;
    }
    m_window = m_hooks.open();
    if (m_window == nullptr)
    {
        return false;
    }
    auto view = std::make_unique<CaptureView>(
        m_windows, output, [this] { Close(); },
        [this](const std::string& selection) { Choose(selection); });
    m_view = view.get();
    m_window->GetRoot().SetContent(std::move(view));
    m_window->SetFocus(m_view);
    m_window->SetOnLayerDone([this] { Close(); });
    m_hooks.say("capture selection open");
    return true;
}

void CaptureOverlay::Close()
{
    if (m_window == nullptr)
    {
        return;
    }
    UI::Window* window = m_window;
    m_window = nullptr;
    m_view = nullptr;
    m_hooks.close(window);
    m_hooks.say("capture selection closed");
}

void CaptureOverlay::Choose(const std::string& selection)
{
    Close();
    m_hooks.take(selection);
}

void CaptureOverlay::Refresh()
{
    if (m_view != nullptr)
    {
        m_view->Changed();
    }
}

} // namespace FeatherOS::Desktop::Shell
