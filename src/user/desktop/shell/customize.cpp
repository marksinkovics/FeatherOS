#include "user/desktop/shell/customize.h"

#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/event.h"
#include "user/ui/layout.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr int32_t BarWidthDesign = 520;
constexpr int32_t PanelPadding = 10;
constexpr int32_t PanelGap = 8;

class EditPanel final : public UI::Box
{
public:
    EditPanel(std::function<void()> escape)
        : UI::Box(Direction::Column), m_escape(std::move(escape))
    {
        SetRole(UI::Role::Group);
        SetLabel("Customize");
    }

    bool Focusable() const override
    {
        return true;
    }

    bool ShowsFocusRing() const override
    {
        return false;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::Rectangle own = Bounds();
        const UI::Rectangle box{0, 0, own.width, own.height};
        canvas.FillRoundedRectangle(box, Px(UI::RadiusLarge), theme.raised);
        canvas.StrokeRoundedRectangle(box, Px(UI::RadiusLarge), BorderWidth(theme), theme.line);
    }

    bool OnKey(const UI::KeyEvent& event) override
    {
        if (event.code == UI::KeyEscape && event.action == UI::KeyAction::Press)
        {
            if (m_escape)
            {
                m_escape();
            }
            return true;
        }
        return false;
    }

private:
    std::function<void()> m_escape;
};

} // namespace

void DrawEditOutline(Graphics::Canvas& canvas, const UI::Rectangle& rect, int32_t unit,
                     Graphics::Color color)
{
    const int32_t dash = 4 * unit;
    const int32_t gap = 3 * unit;
    for (int32_t x = 0; x < rect.width; x += dash + gap)
    {
        const int32_t length = std::min(dash, rect.width - x);
        canvas.FillRectangle({rect.x + x, rect.y, length, unit}, color);
        canvas.FillRectangle({rect.x + x, rect.y + rect.height - unit, length, unit}, color);
    }
    for (int32_t y = 0; y < rect.height; y += dash + gap)
    {
        const int32_t length = std::min(dash, rect.height - y);
        canvas.FillRectangle({rect.x, rect.y + y, unit, length}, color);
        canvas.FillRectangle({rect.x + rect.width - unit, rect.y + y, unit, length}, color);
    }
}

void DrawEditCross(Graphics::Canvas& canvas, const UI::Rectangle& rect, Graphics::Color fill,
                   Graphics::Color mark)
{
    canvas.FillRoundedRectangle(rect, rect.width / 2, fill);
    const int32_t inset = rect.width / 5;
    UI::DrawGlyph(canvas, UI::GlyphId::Close,
                  {rect.x + inset, rect.y + inset, rect.width - 2 * inset, rect.height - 2 * inset},
                  mark);
}

const char* BarStatusLabel(BarItemKind kind)
{
    switch (kind)
    {
    case BarItemKind::Quill:
        return "Quill";
    case BarItemKind::Workspaces:
        return "Workspaces";
    case BarItemKind::Notifications:
        return "Notifications";
    case BarItemKind::Clock:
        return "Clock";
    case BarItemKind::Cpu:
        return "CPU";
    case BarItemKind::Battery:
        return "Battery";
    case BarItemKind::Network:
        return "Network";
    case BarItemKind::Volume:
        return "Sound";
    default:
        return "";
    }
}

EditBar::EditBar(Hooks hooks) : m_hooks(std::move(hooks)) {}

void EditBar::SetScale(int32_t scale)
{
    m_scale = scale;
}

bool EditBar::IsOpen() const
{
    return m_window != nullptr;
}

UI::Window* EditBar::Surface() const
{
    return m_window;
}

UI::Size EditBar::BufferSize() const
{
    return m_size;
}

bool EditBar::Open(int32_t output_width, const std::vector<BarItemKind>& status,
                   const std::vector<EditApp>& apps)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_output_width = output_width;
    Build(status, apps, true);
    return m_window != nullptr;
}

void EditBar::Refresh(const std::vector<BarItemKind>& status, const std::vector<EditApp>& apps)
{
    if (m_window != nullptr)
    {
        Build(status, apps, false);
    }
}

void EditBar::Close()
{
    UI::Window* window = m_window;
    if (window == nullptr)
    {
        return;
    }
    m_window = nullptr;
    if (m_hooks.close)
    {
        m_hooks.close(window);
    }
}

void EditBar::Build(const std::vector<BarItemKind>& status, const std::vector<EditApp>& apps,
                    bool fresh)
{
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    auto panel = std::make_unique<EditPanel>([this] { m_hooks.done(); });
    EditPanel* panel_widget = panel.get();
    panel->SetDetachedScale(m_scale);
    panel->SetSpacing(PanelGap);
    panel->SetPadding({PanelPadding, PanelPadding, PanelPadding, PanelPadding});
    panel->Add(std::make_unique<UI::Label>("Customize: drag to reorder, × to remove",
                                           UI::TypeRole::Body, UI::Tone::Muted));

    const auto row = [&panel](const char* title)
    {
        auto flow = std::make_unique<UI::Flow>();
        flow->SetSpacing(PanelGap, PanelGap);
        flow->Add(std::make_unique<UI::Label>(title, UI::TypeRole::Body, UI::Tone::Muted));
        UI::Flow* raw = flow.get();
        panel->Add(std::move(flow));
        return raw;
    };
    UI::Flow* bar_row = row("Menu bar");
    size_t bar_added = 0;
    for (const BarItemKind kind : AllBarStatus())
    {
        if (std::find(status.begin(), status.end(), kind) != status.end())
        {
            continue;
        }
        auto button = std::make_unique<UI::PushButton>(std::string("Add ") + BarStatusLabel(kind));
        button->SetOnActivated(
            [this, kind]
            {
                if (m_hooks.add_status)
                {
                    m_hooks.add_status(kind);
                }
            });
        bar_row->Add(std::move(button));
        ++bar_added;
    }
    if (bar_added == 0)
    {
        bar_row->Add(std::make_unique<UI::Label>("every item is shown", UI::TypeRole::Body,
                                                 UI::Tone::Muted));
    }
    UI::Flow* dock_row = row("Dock");
    for (size_t index = 0; index < apps.size() && index < EditMaxApps; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("Add " + apps[index].name);
        button->SetOnActivated(
            [this, id = apps[index].id]
            {
                if (m_hooks.add_app)
                {
                    m_hooks.add_app(id);
                }
            });
        dock_row->Add(std::move(button));
    }
    if (apps.empty())
    {
        dock_row->Add(std::make_unique<UI::Label>("every app is in the dock", UI::TypeRole::Body,
                                                  UI::Tone::Muted));
    }
    auto done = std::make_unique<UI::PushButton>("Done", UI::ButtonKind::Primary);
    done->SetOnActivated(
        [this]
        {
            if (m_hooks.done)
            {
                m_hooks.done();
            }
        });
    panel->Add(std::move(done));

    const int32_t width = std::min(px(BarWidthDesign), std::max(m_output_width - px(20), px(200)));
    const UI::Size size{width, panel->Measure(width).height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop;
    placement.margin[1] = px(EditBarTop);
    placement.keyboard = Wire::KeyboardWhileMapped;
    placement.flags = 0;

    if (fresh)
    {
        m_size = size;
        m_window = m_hooks.open ? m_hooks.open(placement, size) : nullptr;
        if (m_window == nullptr)
        {
            return;
        }
        m_window->SetOnLayerDone([this] { m_window = nullptr; });
    }
    else if (!(size == m_size) && m_hooks.resize && m_hooks.resize(m_window, placement, size))
    {
        m_size = size;
    }
    m_window->GetRoot().SetContent(std::move(panel));
    if (!fresh)
    {
        m_window->Resized();
    }
    m_window->SetFocus(panel_widget);
}

} // namespace FeatherOS::Desktop::Shell
