#include "user/desktop/shell/feather_popover.h"

#include "user/desktop/shell/bar_view.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/layout.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint16_t KeypadEnter = 96;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr int32_t BarGapBelow = 3;
constexpr int32_t MinimumLeft = 6;
constexpr int32_t SidePadding = 8;
constexpr int32_t SideRow = 30;
constexpr int32_t SideGlyph = 15;
constexpr int32_t HeaderHeight = 44;
constexpr int32_t MainPadding = 12;
constexpr int32_t FieldHeight = 36;
constexpr int32_t ChipHeight = 26;
constexpr int32_t ChipGap = 4;
constexpr int32_t ResultRow = 36;
constexpr int32_t ResultTile = 24;
constexpr int32_t RowPadding = 8;
constexpr int32_t RowGap = 10;

UI::Insets ShadowDesignInset(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, scale);
    const Graphics::Rectangle area = Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
    const auto design = [scale](int32_t device) { return (device * 1000 + scale - 1) / scale; };
    return {design(-area.x), design(-area.y), design(-area.x), design(area.y + area.height)};
}

// A child that wraps at a width of its own, so that a long name ends in an ellipsis and does not
// push its neighbour out.
class Slot final : public UI::Box
{
public:
    explicit Slot(int32_t width) : UI::Box(Direction::Column), m_width(std::max(width, 0)) {}

    UI::Size Measure(int32_t) override
    {
        return {m_width, UI::Box::Measure(m_width).height};
    }

private:
    int32_t m_width;
};

class Tile final : public UI::Widget
{
public:
    Tile(const FeatherEntry& entry, int32_t size)
        : m_glyph(entry.glyph), m_has_color(entry.has_color), m_color(entry.color), m_size(size)
    {
    }

    UI::Size Measure(int32_t) override
    {
        return {Px(m_size), Px(m_size)};
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const int32_t size = Px(m_size);
        const Graphics::Rectangle square{0, 0, size, size};
        if (m_has_color)
        {
            UI::AppTile tile;
            tile.glyph = m_glyph;
            tile.color = 0xFF000000U | m_color;
            tile.high_contrast = theme.family == UI::Family::HighContrast;
            tile.surface = theme.surface;
            tile.text = theme.text;
            UI::DrawAppTile(canvas, square, tile, UI::TileStyle::Small, Scale());
            return;
        }
        const int32_t radius = (size * 23 + 50) / 100;
        if (theme.family == UI::Family::HighContrast)
        {
            canvas.FillRoundedRectangle(square, radius, theme.surface);
            canvas.StrokeRoundedRectangle(square, radius, Px(UI::ContrastBorderWidth), theme.text);
        }
        else
        {
            canvas.FillRoundedRectangle(square, radius, theme.line);
        }
        const int32_t glyph = (size * 56 + 50) / 100;
        const int32_t offset = (size - glyph) / 2;
        UI::DrawGlyph(canvas, m_glyph, {offset, offset, glyph, glyph}, theme.text);
    }

private:
    UI::GlyphId m_glyph;
    bool m_has_color;
    uint32_t m_color;
    int32_t m_size;
};

} // namespace

// Side column on the left (`sunken`), the search and the list on the right.
class FeatherPopover::Frame final : public UI::Widget
{
public:
    explicit Frame(UI::Insets inset) : m_inset(inset)
    {
        SetRole(UI::Role::Dialog);
        SetLabel("Feather menu");
    }

    UI::Size Measure(int32_t) override
    {
        return {Px(FeatherWidth) + m_inset.left + m_inset.right,
                Px(FeatherHeight) + m_inset.top + m_inset.bottom};
    }

    void Arrange(const UI::Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        const int32_t side = Px(FeatherSideWidth);
        const UI::Rectangle rects[] = {
            {m_inset.left, m_inset.top, side, Px(FeatherHeight)},
            {m_inset.left + side, m_inset.top, Px(FeatherWidth) - side, Px(FeatherHeight)},
        };
        for (size_t index = 0; index < ChildCount() && index < 2; ++index)
        {
            ChildAt(index)->Arrange(rects[index]);
        }
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, Scale());
        const UI::Rectangle box{m_inset.left, m_inset.top, Px(FeatherWidth), Px(FeatherHeight)};
        const int32_t side = Px(FeatherSideWidth);
        const int32_t radius = Px(UI::RadiusLarge);
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Overlay, Scale()),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             false);
        canvas.FillRoundedRectangle(box, radius, theme.sunken);
        // The right part is a rounded rectangle reaching a radius into the side, which the
        // square strip then covers again.
        canvas.FillRoundedRectangle(
            {box.x + side - radius, box.y, box.width - side + radius, box.height}, radius,
            theme.raised);
        canvas.FillRectangle({box.x + side - radius, box.y, radius, box.height}, theme.sunken);
        canvas.FillRectangle({box.x + side, box.y + Px(1), Px(1), box.height - 2 * Px(1)},
                             theme.line);
        canvas.StrokeRoundedRectangle(box, radius, BorderWidth(theme), theme.line);
    }

private:
    UI::Insets m_inset;
};

class FeatherPopover::Field final : public UI::TextField
{
public:
    struct Keys
    {
        std::function<void(int delta)> move;
        std::function<void()> choose;
        std::function<void()> escape;
        std::function<void(bool right)> edge;
    };

    Field(UI::Window& window, Keys keys) : UI::TextField(window), m_keys(std::move(keys)) {}

    bool OnKey(const UI::KeyEvent& event) override
    {
        const uint8_t modifiers =
            event.modifiers & static_cast<uint8_t>(~UI::Mask(UI::Modifier::CapsLock));
        const bool press = event.action != UI::KeyAction::Release;
        if (modifiers == 0)
        {
            switch (event.code)
            {
            case UI::KeyEnter:
            case KeypadEnter:
                if (event.action == UI::KeyAction::Press && m_keys.choose)
                {
                    m_keys.choose();
                }
                return true;
            case KeyUp:
            case KeyDown:
                if (press && m_keys.move)
                {
                    m_keys.move(event.code == KeyDown ? 1 : -1);
                }
                return true;
            case KeyLeft:
            case KeyRight:
            {
                // Inside the text the arrows move the caret; at its end they leave.
                const bool right = event.code == KeyRight;
                const UI::TextBuffer& text = Buffer();
                const bool at_edge =
                    !text.HasSelection() &&
                    (right ? text.Caret() == text.Text().size() : text.Caret() == 0);
                if (!at_edge || !m_keys.edge)
                {
                    break;
                }
                if (event.action == UI::KeyAction::Press)
                {
                    m_keys.edge(right);
                }
                return true;
            }
            case UI::KeyEscape:
                if (event.action == UI::KeyAction::Press && m_keys.escape)
                {
                    m_keys.escape();
                }
                return true;
            default:
                break;
            }
        }
        return UI::TextField::OnKey(event);
    }

private:
    Keys m_keys;
};

// A pressable row: a side action, a chip or a list entry.
class FeatherPopover::Pick final : public UI::Box
{
public:
    Pick(Direction direction, int32_t height, std::function<void()> hover,
         std::function<void()> click)
        : UI::Box(direction), m_height(height), m_hover(std::move(hover)), m_click(std::move(click))
    {
    }

    void SetSelected(bool selected)
    {
        if (m_selected != selected)
        {
            m_selected = selected;
            Invalidate();
        }
    }

    void SetLit(bool lit)
    {
        m_lit = lit;
    }

    UI::Size Measure(int32_t available_width) override
    {
        UI::Size size = UI::Box::Measure(available_width);
        size.height = std::max(size.height, Px(m_height));
        return size;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        if (m_selected || (m_lit && Hovered()))
        {
            canvas.FillRoundedRectangle({0, 0, Bounds().width, Bounds().height},
                                        Px(UI::RadiusMedium), context.theme.accent_soft);
        }
    }

    bool StateAffectsPaint() const override
    {
        return true;
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        switch (event.kind)
        {
        case UI::PointerKind::Enter:
        case UI::PointerKind::Move:
            if (m_hover)
            {
                m_hover();
            }
            return false;
        case UI::PointerKind::Press:
            return event.button == UI::Button::Left;
        case UI::PointerKind::Release:
        {
            const UI::Rectangle bounds = Bounds();
            if (event.button == UI::Button::Left && event.position.x >= 0 &&
                event.position.y >= 0 && event.position.x < bounds.width &&
                event.position.y < bounds.height && m_click)
            {
                m_click();
            }
            return event.button == UI::Button::Left;
        }
        default:
            return false;
        }
    }

private:
    int32_t m_height;
    bool m_selected = false;
    bool m_lit = true;
    std::function<void()> m_hover;
    std::function<void()> m_click;
};

FeatherPopover::FeatherPopover(Hooks hooks) : m_hooks(std::move(hooks)) {}

void FeatherPopover::SetScale(int32_t scale)
{
    m_scale = scale;
}

bool FeatherPopover::IsOpen() const
{
    return m_window != nullptr;
}

FeatherChip FeatherPopover::Chip() const
{
    return m_chip;
}

const std::vector<FeatherEntry>& FeatherPopover::Entries() const
{
    return m_entries;
}

size_t FeatherPopover::Selected() const
{
    return m_selected;
}

UI::Window* FeatherPopover::Surface() const
{
    return m_window;
}

const Wire::SetLayer& FeatherPopover::Placement() const
{
    return m_placement;
}

UI::Size FeatherPopover::BufferSize() const
{
    return m_size;
}

bool FeatherPopover::Open(FeatherSource source, std::vector<FeatherSide> side, std::string user,
                          int32_t anchor_left)
{
    if (m_window != nullptr)
    {
        return true;
    }
    m_source = std::move(source);
    m_side = std::move(side);
    m_user = std::move(user);
    m_query.clear();
    m_selected = 0;
    m_moved = false;
    m_left = std::max(anchor_left, UI::ScalePx(MinimumLeft, m_scale));

    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{px(design.left), px(design.top), px(design.right), px(design.bottom)};
    m_size = {px(FeatherWidth) + inset.left + inset.right,
              px(FeatherHeight) + inset.top + inset.bottom};
    m_placement = {};
    m_placement.layer = Wire::LayerPopover;
    m_placement.edges = Wire::EdgeTop | Wire::EdgeLeft;
    m_placement.margin[0] = m_left;
    m_placement.margin[1] = px(BarHeight) + px(BarGapBelow);
    m_placement.inset[0] = inset.left;
    m_placement.inset[1] = inset.top;
    m_placement.inset[2] = inset.right;
    m_placement.inset[3] = inset.bottom;
    m_placement.keyboard = Wire::KeyboardWhileMapped;
    m_placement.flags = Wire::LayerDismissable;
    m_window = m_hooks.open ? m_hooks.open(m_placement, m_size) : nullptr;
    if (m_window == nullptr)
    {
        return false;
    }
    m_window->SetOnLayerDone([this] { Ended(); });
    Build();
    return true;
}

void FeatherPopover::Close()
{
    UI::Window* window = m_window;
    if (window == nullptr)
    {
        return;
    }
    m_window = nullptr;
    m_field = nullptr;
    m_list = nullptr;
    m_scroll = nullptr;
    m_chips.clear();
    m_rows.clear();
    if (m_hooks.close)
    {
        m_hooks.close(window);
    }
    if (m_hooks.closed)
    {
        m_hooks.closed();
    }
}

void FeatherPopover::Ended()
{
    Close();
}

void FeatherPopover::Build()
{
    const UI::Insets design = ShadowDesignInset(m_scale);
    const UI::Insets inset{UI::ScalePx(design.left, m_scale), UI::ScalePx(design.top, m_scale),
                           UI::ScalePx(design.right, m_scale), UI::ScalePx(design.bottom, m_scale)};
    auto frame = std::make_unique<Frame>(inset);

    auto side = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    side->SetPadding({SidePadding, SidePadding, SidePadding, SidePadding});
    side->SetSpacing(2);
    {
        auto who = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        who->SetSpacing(RowGap);
        who->SetPadding({RowPadding, 0, RowPadding, 6});
        auto glyph = std::make_unique<UI::GlyphView>(UI::GlyphId::User, 17, UI::Tone::Accent);
        glyph->SetLayout({0, UI::Align::Center, false});
        who->Add(std::move(glyph));
        auto name = std::make_unique<UI::Label>(m_user, UI::TypeRole::Body);
        name->SetLayout({0, UI::Align::Center, false});
        who->Add(std::move(name));
        side->Add(std::move(who));
    }
    for (size_t index = 0; index < m_side.size(); ++index)
    {
        const FeatherSide& entry = m_side[index];
        if (entry.separator)
        {
            side->Add(std::make_unique<UI::Separator>());
            continue;
        }
        auto row = std::make_unique<Pick>(UI::Box::Direction::Row, SideRow, nullptr,
                                          [this, index]
                                          {
                                              if (index >= m_side.size() || !m_side[index].enabled)
                                              {
                                                  return;
                                              }
                                              Close();
                                              if (m_hooks.side)
                                              {
                                                  m_hooks.side(index);
                                              }
                                          });
        row->SetRole(UI::Role::MenuItem);
        row->SetLabel(entry.label);
        row->SetLit(entry.enabled);
        row->SetSpacing(RowGap);
        row->SetPadding({RowPadding, 0, RowPadding, 0});
        const UI::Tone tone = entry.enabled ? UI::Tone::Text : UI::Tone::Muted;
        auto glyph = std::make_unique<UI::GlyphView>(entry.glyph, SideGlyph, tone);
        glyph->SetLayout({0, UI::Align::Center, false});
        row->Add(std::move(glyph));
        auto label = std::make_unique<UI::Label>(entry.label, UI::TypeRole::Body, tone);
        label->SetLayout({0, UI::Align::Center, false});
        row->Add(std::move(label));
        side->Add(std::move(row));
    }
    frame->Add(std::move(side));

    auto main = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    main->SetPadding({MainPadding, MainPadding, MainPadding, MainPadding});
    main->SetSpacing(8);

    Field::Keys keys;
    keys.move = [this](int delta) { Move(delta); };
    keys.choose = [this] { Choose(); };
    keys.escape = [this] { Close(); };
    keys.edge = [this](bool right)
    {
        if (m_hooks.edge)
        {
            m_hooks.edge(right);
        }
    };
    auto field = std::make_unique<Field>(*m_window, std::move(keys));
    m_field = field.get();
    field->SetPlaceholder("Search apps and settings");
    field->SetLabel("Search apps and settings");
    field->SetOnChanged([this] { Retext(); });
    main->Add(std::move(field));

    // Seven chips do not fit one line of the 386 wide column: the prototype wraps them.
    auto chips = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    chips->SetSpacing(ChipGap);
    for (size_t first : {size_t{0}, size_t{4}})
    {
        auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        line->SetSpacing(ChipGap);
        for (size_t index = first; index < std::min(first + 4, FeatherChipCount); ++index)
        {
            const auto chip = static_cast<FeatherChip>(index);
            auto pick = std::make_unique<Pick>(UI::Box::Direction::Row, ChipHeight, nullptr,
                                               [this, chip] { SetChip(chip); });
            pick->SetRole(UI::Role::Button);
            pick->SetLabel(FeatherChipName(chip));
            pick->SetPadding({RowPadding, 0, RowPadding, 0});
            auto label = std::make_unique<UI::Label>(FeatherChipName(chip), UI::TypeRole::Body,
                                                     UI::Tone::Muted);
            label->SetLayout({0, UI::Align::Center, false});
            pick->Add(std::move(label));
            pick->SetLayout({0, UI::Align::Center, false});
            m_chips.push_back(pick.get());
            line->Add(std::move(pick));
        }
        chips->Add(std::move(line));
    }
    main->Add(std::move(chips));

    auto list = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    m_list = list.get();
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Results");
    scroll->SetScrollAxes(false, true);
    scroll->SetFocusable(false);
    scroll->SetContent(std::move(list));
    scroll->SetLayout({1, UI::Align::Fill, true});
    m_scroll = scroll.get();
    main->Add(std::move(scroll));
    frame->Add(std::move(main));

    m_window->GetRoot().SetContent(std::move(frame));
    Fill();
    m_window->SetFocus(m_field);
}

void FeatherPopover::SetChip(FeatherChip chip)
{
    m_chip = chip;
    m_selected = 0;
    m_moved = false;
    if (m_field != nullptr)
    {
        m_field->SetText("");
        m_query.clear();
        m_window->SetFocus(m_field);
        Fill();
    }
}

void FeatherPopover::Retext()
{
    if (m_field == nullptr || m_field->Text() == m_query)
    {
        return;
    }
    m_query = m_field->Text();
    m_selected = 0;
    m_moved = false;
    Fill();
}

namespace
{

void Clear(UI::Widget& parent)
{
    while (parent.ChildCount() > 0)
    {
        parent.Remove(*parent.ChildAt(0));
    }
}

} // namespace

void FeatherPopover::Fill()
{
    if (m_list == nullptr)
    {
        return;
    }
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    m_entries = FeatherList(m_source, m_chip, m_query);
    if (m_hooks.say)
    {
        m_hooks.say("feather list " + std::string(FeatherChipName(m_chip)) + " query \"" + m_query +
                    "\" " + std::to_string(m_entries.size()));
    }
    m_selected = std::min(m_selected, m_entries.empty() ? 0 : m_entries.size() - 1);

    const int32_t list_width = px(FeatherWidth - FeatherSideWidth - 2 * MainPadding) -
                               px(UI::ScrollView::Gutter) - 2 * px(RowPadding) - px(ResultTile) -
                               px(RowGap);
    Clear(*m_list);
    m_rows.clear();
    for (size_t index = 0; index < m_entries.size(); ++index)
    {
        const FeatherEntry& entry = m_entries[index];
        auto row = std::make_unique<Pick>(
            UI::Box::Direction::Row, ResultRow,
            [this, index]
            {
                if (m_selected != index)
                {
                    m_selected = index;
                    m_moved = true;
                    Mark();
                }
            },
            [this, index]
            {
                m_selected = index;
                Choose();
            });
        row->SetRole(UI::Role::ListItem);
        row->SetLabel(entry.name);
        row->SetSpacing(RowGap);
        row->SetPadding({RowPadding, 0, RowPadding, 0});
        auto tile = std::make_unique<Tile>(entry, ResultTile);
        tile->SetLayout({0, UI::Align::Center, false});
        row->Add(std::move(tile));
        auto text = std::make_unique<Slot>(list_width);
        const UI::Tone tone = entry.enabled ? UI::Tone::Text : UI::Tone::Muted;
        text->Add(std::make_unique<UI::Label>(entry.name, UI::TypeRole::Body, tone));
        text->Add(
            std::make_unique<UI::Label>(entry.enabled ? entry.description : entry.disabled_reason,
                                        UI::TypeRole::Body, UI::Tone::Muted));
        text->SetLayout({0, UI::Align::Center, false});
        row->Add(std::move(text));
        m_rows.push_back(row.get());
        m_list->Add(std::move(row));
    }
    if (m_entries.empty())
    {
        auto empty = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        empty->SetPadding({RowPadding, 12, RowPadding, 0});
        empty->Add(std::make_unique<UI::Label>(
            m_query.empty() ? "Nothing here yet." : "Nothing matches “" + m_query + "”.",
            UI::TypeRole::Body, UI::Tone::Muted));
        m_list->Add(std::move(empty));
    }
    m_list->InvalidateLayout();
    static_cast<UI::ScrollView*>(m_scroll)->ScrollTo(0, 0);
    Mark();
    m_window->GetRoot().Layout();
}

void FeatherPopover::Mark()
{
    for (size_t index = 0; index < m_chips.size(); ++index)
    {
        m_chips[index]->SetSelected(m_query.empty() && index == static_cast<size_t>(m_chip));
    }
    // The prototype marks the row only while searching; arrows and hover mark it too.
    const bool show = !m_query.empty() || m_moved;
    for (size_t index = 0; index < m_rows.size(); ++index)
    {
        m_rows[index]->SetSelected(show && index == m_selected);
    }
}

void FeatherPopover::Move(int delta)
{
    if (m_entries.empty())
    {
        return;
    }
    const size_t last = m_entries.size() - 1;
    m_selected = delta > 0 ? std::min(m_selected + 1, last) : (m_selected > 0 ? m_selected - 1 : 0);
    m_moved = true;
    Mark();
    if (m_selected < m_rows.size())
    {
        Pick* row = m_rows[m_selected];
        row->Reveal({0, 0, row->Bounds().width, row->Bounds().height});
    }
}

void FeatherPopover::Choose()
{
    if (m_selected >= m_entries.size() || !m_entries[m_selected].enabled)
    {
        return;
    }
    const FeatherEntry entry = m_entries[m_selected];
    Close();
    if (m_hooks.run)
    {
        m_hooks.run(entry);
    }
}

} // namespace FeatherOS::Desktop::Shell
