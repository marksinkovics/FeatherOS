#include "user/desktop/shell/popover.h"

#include "user/desktop/shell/bar_view.h"
#include "user/desktop/shell/calendar.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/shell/toast_layer.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/toggle.h"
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
        return {Px(RowTextWidth), UI::Box::Measure(Px(RowTextWidth)).height};
    }
};

// The 290 px panel and its shadow, which the buffer has around it.
class Panel final : public UI::Box
{
public:
    Panel(UI::Insets inset, std::function<void()> escape, const char* label, bool focusable = false)
        : UI::Box(Direction::Column), m_inset(inset), m_escape(std::move(escape)),
          m_focusable(focusable)
    {
        SetRole(UI::Role::Group);
        SetLabel(label);
    }

    // A panel with nothing to focus takes the keyboard itself, for Escape.
    bool Focusable() const override
    {
        return m_focusable;
    }

    bool ShowsFocusRing() const override
    {
        return false;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Menu, Scale());
        const UI::Rectangle own = Bounds();
        const UI::Rectangle box{m_inset.left, m_inset.top, own.width - m_inset.left - m_inset.right,
                                own.height - m_inset.top - m_inset.bottom};
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Menu, Scale()),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             false);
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
    UI::Insets m_inset;
    std::function<void()> m_escape;
    bool m_focusable;
};

// Design pixels, rounded up so that the scaled inset holds the scaled shadow.
UI::Insets ShadowDesignInset(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Menu, scale);
    const Graphics::Rectangle area = Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
    const auto design = [scale](int32_t device) { return (device * 1000 + scale - 1) / scale; };
    return {design(-area.x), design(-area.y), design(-area.x), design(area.y + area.height)};
}

std::unique_ptr<UI::Widget> MakeRow(const Notice& notice, int64_t now_ms,
                                    std::function<void()> remove, std::function<void()> act,
                                    std::function<void()> details, int32_t scale)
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
        auto body = std::make_unique<UI::Label>(ClampLines(std::string(notice.body.Bytes()),
                                                           UI::ScalePx(RowTextWidth, scale),
                                                           RowBodyLines, scale),
                                                UI::TypeRole::Body, UI::Tone::Muted);
        body->SetWrapping(true);
        text->Add(std::move(body));
    }
    text->Add(std::make_unique<UI::Label>(NoticeAge(now_ms - notice.posted_ms), UI::TypeRole::Body,
                                          UI::Tone::Muted));
    if (notice.action != NoticeAction::None)
    {
        auto button = std::make_unique<UI::PushButton>(NoticeActionText(notice.action));
        button->SetOnActivated(std::move(act));
        text->Add(std::move(button));
    }
    if (!notice.details.empty())
    {
        auto button = std::make_unique<UI::PushButton>("Details");
        button->SetOnActivated(std::move(details));
        text->Add(std::move(button));
    }
    row->Add(std::move(text));
    auto close = std::make_unique<UI::PushButton>("", UI::ButtonKind::Quiet);
    close->SetGlyph(UI::GlyphId::Close);
    close->SetLabel("Remove");
    close->SetOnActivated(std::move(remove));
    row->Add(std::move(close));
    return row;
}

constexpr int32_t DayWidth = 32;

class DayCell final : public UI::Box
{
public:
    explicit DayCell(bool today) : UI::Box(Direction::Column), m_today(today)
    {
        SetPadding({0, 3, 0, 3});
    }

    UI::Size Measure(int32_t) override
    {
        return {Px(DayWidth), UI::Box::Measure(Px(DayWidth)).height};
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        if (m_today)
        {
            canvas.FillRoundedRectangle({0, 0, Bounds().width, Bounds().height},
                                        Px(UI::RadiusSmall), context.theme.accent);
        }
    }

private:
    bool m_today;
};

std::unique_ptr<UI::Widget> MakeDay(int32_t day, bool today)
{
    auto cell = std::make_unique<DayCell>(today);
    if (day != 0)
    {
        auto label = std::make_unique<UI::Label>(std::to_string(day), UI::TypeRole::Body,
                                                 today ? UI::Tone::OnAccent : UI::Tone::Text);
        label->SetLayout({0, UI::Align::Center, false});
        cell->Add(std::move(label));
    }
    if (today)
    {
        cell->SetIdentifier("today");
    }
    return cell;
}

std::unique_ptr<UI::Widget> MakeWeekdays()
{
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    for (const char* name : {"M", "T", "W", "T", "F", "S", "S"})
    {
        auto cell = std::make_unique<DayCell>(false);
        auto label = std::make_unique<UI::Label>(name, UI::TypeRole::Body, UI::Tone::Muted);
        label->SetLayout({0, UI::Align::Center, false});
        cell->Add(std::move(label));
        row->Add(std::move(cell));
    }
    return row;
}

std::unique_ptr<UI::Widget> MakeMonth(const CalendarMonth& month)
{
    auto grid = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    grid->SetSpacing(1);
    grid->SetLayout({0, UI::Align::Center, false});
    grid->SetRole(UI::Role::Group);
    grid->SetLabel("Month");
    grid->Add(MakeWeekdays());
    for (int32_t week = 0; week < month.Weeks(); ++week)
    {
        auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        for (int32_t column = 0; column < 7; ++column)
        {
            const int32_t day = month.DayAt(week, column);
            row->Add(MakeDay(day, day != 0 && day == month.today));
        }
        grid->Add(std::move(row));
    }
    return grid;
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

void NoticePopover::SetScale(int32_t scale)
{
    m_scale = scale;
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
    m_right = std::max(output_width - anchor_right, UI::ScalePx(MinimumRight, m_scale));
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
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{px(design.left), px(design.top), px(design.right), px(design.bottom)};
    const int32_t content = PopoverWidth - 2 * PopoverPadding;
    auto panel = std::make_unique<Panel>(inset, [this] { Close(); }, "Notifications");
    panel->SetDetachedScale(m_scale);
    panel->SetSpacing(PopoverGap);
    panel->SetPadding({design.left + PopoverPadding, design.top + PopoverPadding,
                       design.right + PopoverPadding, design.bottom + PopoverPadding});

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
        rows->SetDetachedScale(m_scale);
        rows->SetSpacing(RowGap);
        for (const Notice& notice : model.Notices())
        {
            rows->Add(MakeRow(
                notice, now_ms,
                [this, serial = notice.serial]
                {
                    if (m_hooks.remove)
                    {
                        m_hooks.remove(serial);
                    }
                },
                [this, serial = notice.serial]
                {
                    if (m_hooks.act)
                    {
                        m_hooks.act(serial);
                    }
                },
                [this, serial = notice.serial]
                {
                    if (m_hooks.details)
                    {
                        m_hooks.details(serial);
                    }
                },
                m_scale));
        }
        const int32_t natural = rows->Measure(px(content) - px(UI::ScrollView::Gutter)).height;
        // SetPreferredSize takes design pixels; the measured height is device pixels.
        const int32_t natural_design = (natural * 1000 + m_scale - 1) / m_scale;
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetLabel("Notices");
        scroll->SetScrollAxes(false, true);
        scroll->SetFocusable(false);
        scroll->SetPreferredSize({content, std::min(natural_design, PopoverListMaxHeight)});
        scroll->SetContent(std::move(rows));
        panel->Add(std::move(scroll));
    }

    const int32_t width = px(PopoverWidth) + inset.left + inset.right;
    const int32_t height = panel->Measure(width).height;
    const UI::Size size{width, height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = px(BarHeight) + px(BarGapBelow);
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

ClockPopover::ClockPopover(Hooks hooks) : m_hooks(std::move(hooks)) {}

UI::Window* ClockPopover::Surface() const
{
    return m_window;
}

const Wire::SetLayer& ClockPopover::Placement() const
{
    return m_placement;
}

UI::Size ClockPopover::BufferSize() const
{
    return m_size;
}

void ClockPopover::SetScale(int32_t scale)
{
    m_scale = scale;
}

void ClockPopover::SetTwelveHour(bool twelve_hour)
{
    m_twelve_hour = twelve_hour;
}

bool ClockPopover::IsOpen() const
{
    return m_window != nullptr;
}

bool ClockPopover::Open(int64_t epoch_seconds, int32_t output_width, int32_t anchor_right)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_right = std::max(output_width - anchor_right, UI::ScalePx(MinimumRight, m_scale));
    Build(epoch_seconds, true);
    return m_window != nullptr;
}

void ClockPopover::Refresh(int64_t epoch_seconds)
{
    if (m_window != nullptr)
    {
        Build(epoch_seconds, false);
    }
}

void ClockPopover::Close()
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

void ClockPopover::Build(int64_t epoch_seconds, bool fresh)
{
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{px(design.left), px(design.top), px(design.right), px(design.bottom)};
    auto panel = std::make_unique<Panel>(inset, [this] { Close(); }, "Calendar", true);
    Panel* panel_widget = panel.get();
    panel->SetDetachedScale(m_scale);
    panel->SetSpacing(PopoverGap);
    panel->SetPadding({design.left + PopoverPadding, design.top + PopoverPadding,
                       design.right + PopoverPadding, design.bottom + PopoverPadding});
    panel->Add(
        std::make_unique<UI::Label>(ClockTime(epoch_seconds, m_twelve_hour), UI::TypeRole::Large));
    panel->Add(
        std::make_unique<UI::Label>(ClockDate(epoch_seconds), UI::TypeRole::Body, UI::Tone::Muted));
    panel->Add(MakeMonth(MonthOf(ZoneSeconds(epoch_seconds))));

    const int32_t width = px(ClockPopoverWidth) + inset.left + inset.right;
    const int32_t height = panel->Measure(width).height;
    const UI::Size size{width, height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = px(BarHeight) + px(BarGapBelow);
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
        m_window->SetOnLayerDone([this] { Close(); });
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
    m_window->SetFocus(panel_widget);
}

NetworkPopover::NetworkPopover(Hooks hooks) : m_hooks(std::move(hooks)) {}

UI::Window* NetworkPopover::Surface() const
{
    return m_window;
}

UI::Size NetworkPopover::BufferSize() const
{
    return m_size;
}

void NetworkPopover::SetScale(int32_t scale)
{
    m_scale = scale;
}

bool NetworkPopover::IsOpen() const
{
    return m_window != nullptr;
}

bool NetworkPopover::Open(const NetworkState& state, int32_t output_width, int32_t anchor_right)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_right = std::max(output_width - anchor_right, UI::ScalePx(MinimumRight, m_scale));
    Build(state, true);
    return m_window != nullptr;
}

void NetworkPopover::Refresh(const NetworkState& state)
{
    if (m_window != nullptr)
    {
        Build(state, false);
    }
}

void NetworkPopover::Close()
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

void NetworkPopover::Build(const NetworkState& state, bool fresh)
{
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{px(design.left), px(design.top), px(design.right), px(design.bottom)};
    auto panel = std::make_unique<Panel>(inset, [this] { Close(); }, "Network", true);
    Panel* panel_widget = panel.get();
    panel->SetDetachedScale(m_scale);
    panel->SetSpacing(PopoverGap);
    panel->SetPadding({design.left + PopoverPadding, design.top + PopoverPadding,
                       design.right + PopoverPadding, design.bottom + PopoverPadding});
    const auto add = [&panel](const std::string& text, UI::Tone tone)
    { panel->Add(std::make_unique<UI::Label>(text, UI::TypeRole::Body, tone)); };
    add("Ethernet", UI::Tone::Text);
    add(!state.present ? "No network adapter" : (state.up ? "Connected" : "Not connected"),
        UI::Tone::Muted);
    const std::pair<const char*, const std::string*> rows[] = {{"Address ", &state.address},
                                                               {"Gateway ", &state.gateway},
                                                               {"DNS ", &state.dns},
                                                               {"IPv6 ", &state.ipv6}};
    for (const auto& [name, value] : rows)
    {
        if (!value->empty())
        {
            add(name + *value, UI::Tone::Muted);
        }
    }
    auto settings = std::make_unique<UI::PushButton>("Network Settings\xE2\x80\xA6");
    settings->SetOnActivated(
        [this]
        {
            if (m_hooks.settings)
            {
                m_hooks.settings();
            }
        });
    panel->Add(std::move(settings));

    const int32_t width = px(NetworkPopoverWidth) + inset.left + inset.right;
    const UI::Size size{width, panel->Measure(width).height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = px(BarHeight) + px(BarGapBelow);
    placement.margin[2] = m_right;
    placement.inset[0] = inset.left;
    placement.inset[1] = inset.top;
    placement.inset[2] = inset.right;
    placement.inset[3] = inset.bottom;
    placement.keyboard = Wire::KeyboardWhileMapped;
    placement.flags = Wire::LayerDismissable;

    if (fresh)
    {
        m_size = size;
        m_window = m_hooks.open ? m_hooks.open(placement, size) : nullptr;
        if (m_window == nullptr)
        {
            return;
        }
        m_window->SetOnLayerDone([this] { Close(); });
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

VolumePopover::VolumePopover(Hooks hooks) : m_hooks(std::move(hooks)) {}

UI::Window* VolumePopover::Surface() const
{
    return m_window;
}

UI::Size VolumePopover::BufferSize() const
{
    return m_size;
}

void VolumePopover::SetScale(int32_t scale)
{
    m_scale = scale;
}

bool VolumePopover::IsOpen() const
{
    return m_window != nullptr;
}

bool VolumePopover::Open(const SoundState& state, int32_t output_width, int32_t anchor_right)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_right = std::max(output_width - anchor_right, UI::ScalePx(MinimumRight, m_scale));
    Build(state);
    return m_window != nullptr;
}

void VolumePopover::Close()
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

void VolumePopover::Build(const SoundState& state)
{
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{px(design.left), px(design.top), px(design.right), px(design.bottom)};
    auto panel = std::make_unique<Panel>(inset, [this] { Close(); }, "Sound", true);
    Panel* panel_widget = panel.get();
    panel->SetDetachedScale(m_scale);
    panel->SetSpacing(PopoverGap);
    panel->SetPadding({design.left + PopoverPadding, design.top + PopoverPadding,
                       design.right + PopoverPadding, design.bottom + PopoverPadding});
    m_state = state;
    if (state.present)
    {
        auto slider = std::make_unique<UI::Slider>();
        slider->SetLabel("Volume");
        slider->SetRange(0, 100);
        slider->SetStep(5);
        slider->SetValue(static_cast<int32_t>(state.volume));
        slider->SetOnChanged(
            [this](int32_t value)
            {
                m_state.volume = static_cast<uint32_t>(value);
                if (m_hooks.change)
                {
                    m_hooks.change(m_state.volume, m_state.muted);
                }
            });
        panel->Add(std::move(slider));
        auto mute = std::make_unique<UI::Switch>("Mute");
        mute->SetChecked(state.muted);
        mute->SetOnToggled(
            [this](bool on)
            {
                m_state.muted = on;
                if (m_hooks.change)
                {
                    m_hooks.change(m_state.volume, m_state.muted);
                }
            });
        panel->Add(std::move(mute));
    }
    else
    {
        auto reason =
            std::make_unique<UI::Label>(state.reason, UI::TypeRole::Body, UI::Tone::Muted);
        reason->SetWrapping(true);
        panel->Add(std::move(reason));
    }
    auto settings = std::make_unique<UI::PushButton>("Sound Settings\xE2\x80\xA6");
    settings->SetOnActivated(
        [this]
        {
            if (m_hooks.settings)
            {
                m_hooks.settings();
            }
        });
    panel->Add(std::move(settings));

    const int32_t width = px(VolumePopoverWidth) + inset.left + inset.right;
    const UI::Size size{width, panel->Measure(width).height};
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerPopover;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = px(BarHeight) + px(BarGapBelow);
    placement.margin[2] = m_right;
    placement.inset[0] = inset.left;
    placement.inset[1] = inset.top;
    placement.inset[2] = inset.right;
    placement.inset[3] = inset.bottom;
    placement.keyboard = Wire::KeyboardWhileMapped;
    placement.flags = Wire::LayerDismissable;

    m_size = size;
    m_window = m_hooks.open ? m_hooks.open(placement, size) : nullptr;
    if (m_window == nullptr)
    {
        return;
    }
    m_window->SetOnLayerDone([this] { Close(); });
    m_window->GetRoot().SetContent(std::move(panel));
    m_window->SetFocus(panel_widget);
}

} // namespace FeatherOS::Desktop::Shell
