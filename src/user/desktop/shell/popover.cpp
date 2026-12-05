#include "user/desktop/shell/popover.h"

#include "user/desktop/shell/bar_view.h"
#include "user/desktop/shell/toast_layer.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr int32_t BarGapBelow = 3;
constexpr int32_t MinimumRight = 6;
constexpr int32_t RowGap = 6;
constexpr int32_t RemoveWidth = 28;
constexpr int32_t RowTextWidth =
    PopoverWidth - 2 * PopoverPadding - UI::ScrollView::Gutter - 20 - RemoveWidth - 2 * PopoverGap;
constexpr size_t RowBodyLines = 3;

// A row measures its children at their natural width and never shrinks them, so the text needs a
// width of its own to wrap at.
class TextColumn final : public UI::Box
{
public:
    TextColumn() : UI::Box(Direction::Column) {}

    UI::Size Measure(int32_t) override
    {
        return {RowTextWidth, UI::Box::Measure(RowTextWidth).height};
    }
};

// The 290 px panel and its shadow, which the buffer has around it.
class Panel final : public UI::Box
{
public:
    Panel(UI::Insets inset, std::function<void()> escape)
        : UI::Box(Direction::Column), m_inset(inset), m_escape(std::move(escape))
    {
        SetRole(UI::Role::Group);
        SetLabel("Notifications");
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::ShadowSpec& spec = UI::ShadowSpecOf(UI::ShadowRole::Menu);
        const UI::Rectangle own = Bounds();
        const UI::Rectangle box{m_inset.left, m_inset.top, own.width - m_inset.left - m_inset.right,
                                own.height - m_inset.top - m_inset.bottom};
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Menu),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             false);
        canvas.FillRoundedRectangle(box, UI::RadiusLarge, theme.raised);
        canvas.StrokeRoundedRectangle(
            box, UI::RadiusLarge,
            theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1, theme.line);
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
    UI::Insets m_inset;
    std::function<void()> m_escape;
};

UI::Insets ShadowInset()
{
    const UI::ShadowSpec& spec = UI::ShadowSpecOf(UI::ShadowRole::Menu);
    const Graphics::Rectangle area = Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
    return {-area.x, -area.y, -area.x, area.y + area.height};
}

std::unique_ptr<UI::Widget> MakeRow(const Notice& notice, int64_t now_ms,
                                    std::function<void()> remove)
{
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    row->SetSpacing(PopoverGap);
    auto glyph = std::make_unique<UI::GlyphView>(NoticeGlyph(notice.glyph), 20, UI::Tone::Accent);
    row->Add(std::move(glyph));
    auto text = std::make_unique<TextColumn>();
    auto title = std::make_unique<UI::Label>(notice.title.Bytes());
    title->SetWrapping(true);
    text->Add(std::move(title));
    if (!notice.body.Bytes().empty())
    {
        auto body = std::make_unique<UI::Label>(
            ClampLines(std::string(notice.body.Bytes()), RowTextWidth, RowBodyLines),
            UI::TypeRole::Body, UI::Tone::Muted);
        body->SetWrapping(true);
        text->Add(std::move(body));
    }
    text->Add(std::make_unique<UI::Label>(NoticeAge(now_ms - notice.posted_ms), UI::TypeRole::Body,
                                          UI::Tone::Muted));
    row->Add(std::move(text));
    auto close = std::make_unique<UI::PushButton>("", UI::ButtonKind::Quiet);
    close->SetGlyph(UI::GlyphId::Close);
    close->SetLabel("Remove");
    close->SetOnActivated(std::move(remove));
    row->Add(std::move(close));
    return row;
}

} // namespace

NoticePopover::NoticePopover(Hooks hooks) : m_hooks(std::move(hooks)) {}

UI::Window* NoticePopover::Surface() const
{
    return m_window;
}

const Wire::SetLayer& NoticePopover::Placement() const
{
    return m_placement;
}

UI::Size NoticePopover::BufferSize() const
{
    return m_size;
}

bool NoticePopover::IsOpen() const
{
    return m_window != nullptr;
}

bool NoticePopover::Open(const NoticeModel& model, int64_t now_ms, int32_t output_width,
                         int32_t anchor_right)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_right = std::max(output_width - anchor_right, MinimumRight);
    Build(model, now_ms, true);
    return m_window != nullptr;
}

void NoticePopover::Refresh(const NoticeModel& model, int64_t now_ms)
{
    if (m_window != nullptr)
    {
        Build(model, now_ms, false);
    }
}

void NoticePopover::Close()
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
    if (m_hooks.closed)
    {
        m_hooks.closed();
    }
}

void NoticePopover::Ended()
{
    Close();
}

void NoticePopover::Build(const NoticeModel& model, int64_t now_ms, bool fresh)
{
    const UI::Insets inset = ShadowInset();
    const int32_t content = PopoverWidth - 2 * PopoverPadding;
    auto panel = std::make_unique<Panel>(inset, [this] { Close(); });
    panel->SetSpacing(PopoverGap);
    panel->SetPadding({inset.left + PopoverPadding, inset.top + PopoverPadding,
                       inset.right + PopoverPadding, inset.bottom + PopoverPadding});

    auto header = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    auto heading = std::make_unique<UI::Label>("Notifications", UI::TypeRole::Heading);
    heading->SetLayout({1, UI::Align::Center, false});
    header->Add(std::move(heading));
    auto clear = std::make_unique<UI::PushButton>("Clear All", UI::ButtonKind::Quiet);
    clear->SetEnabled(!model.Notices().empty());
    clear->SetOnActivated(
        [this]
        {
            if (m_hooks.clear)
            {
                m_hooks.clear();
            }
        });
    header->Add(std::move(clear));
    panel->Add(std::move(header));

    auto dnd = std::make_unique<UI::Switch>("Do Not Disturb");
    dnd->SetChecked(model.Dnd());
    UI::Switch* dnd_switch = dnd.get();
    dnd->SetOnToggled(
        [this](bool on)
        {
            if (m_hooks.dnd)
            {
                m_hooks.dnd(on);
            }
        });
    panel->Add(std::move(dnd));

    if (model.Notices().empty())
    {
        panel->Add(
            std::make_unique<UI::Label>("No notifications", UI::TypeRole::Body, UI::Tone::Muted));
    }
    else
    {
        auto rows = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        rows->SetSpacing(RowGap);
        for (const Notice& notice : model.Notices())
        {
            rows->Add(MakeRow(notice, now_ms,
                              [this, serial = notice.serial]
                              {
                                  if (m_hooks.remove)
                                  {
                                      m_hooks.remove(serial);
                                  }
                              }));
        }
        const int32_t natural = rows->Measure(content - UI::ScrollView::Gutter).height;
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetLabel("Notices");
        scroll->SetScrollAxes(false, true);
        scroll->SetFocusable(false);
        scroll->SetPreferredSize({content, std::min(natural, PopoverListMaxHeight)});
        scroll->SetContent(std::move(rows));
        panel->Add(std::move(scroll));
    }

    const int32_t width = PopoverWidth + inset.left + inset.right;
    const int32_t height = panel->Measure(width).height;
    const UI::Size size{width, height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = BarHeight + BarGapBelow;
    placement.margin[2] = m_right;
    placement.inset[0] = inset.left;
    placement.inset[1] = inset.top;
    placement.inset[2] = inset.right;
    placement.inset[3] = inset.bottom;
    placement.keyboard = Wire::KeyboardWhileMapped;
    placement.flags = Wire::LayerDismissable;

    if (fresh)
    {
        m_placement = placement;
        m_size = size;
        m_window = m_hooks.open ? m_hooks.open(placement, size) : nullptr;
        if (m_window == nullptr)
        {
            return;
        }
        m_window->SetOnLayerDone([this] { Ended(); });
    }
    else if (!(size == m_size) && m_hooks.resize && m_hooks.resize(m_window, placement, size))
    {
        m_placement = placement;
        m_size = size;
    }
    m_window->GetRoot().SetContent(std::move(panel));
    if (!fresh)
    {
        m_window->Resized();
    }
    // Escape reaches the panel through the focus chain, so something inside it must hold the focus.
    m_window->SetFocus(dnd_switch);
}

} // namespace FeatherOS::Desktop::Shell
