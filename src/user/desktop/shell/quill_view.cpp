#include "user/desktop/shell/quill_view.h"

#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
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
constexpr int32_t BoxMargin = 12;
constexpr int32_t TopMinimum = 8;
constexpr int32_t TopMaximum = 104;
constexpr int32_t RowPadding = 8;
constexpr int32_t RowGap = 10;
constexpr int32_t RowTile = 24;
constexpr int32_t DetailTile = 36;
constexpr int32_t DetailPadding = 14;
constexpr int32_t HeaderPadding = 16;
constexpr int32_t ListPadding = 6;
constexpr int32_t ChipGap = 6;
constexpr int32_t BoxMinimumWidth = 240;
constexpr int32_t BoxMinimumHeight = 160;

struct Mode
{
    const char* prefix;
    const char* name;
};

constexpr Mode Modes[] = {
    {">", "Commands"}, {"=", "Calculate"}, {"$", "Run"}, {"/", "Files"}, {"@", "Windows"}};

// Wraps a child at a width of its own: a row never shrinks its children, and a long name must
// end in an ellipsis rather than push its neighbour out.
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
    Tile(const Item& item, int32_t size, UI::TileStyle style)
        : m_glyph(item.glyph), m_has_color(item.has_color), m_color(item.color), m_size(size),
          m_style(style)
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
            UI::DrawAppTile(canvas, square, tile, m_style, Scale());
            return;
        }
        const int32_t radius = (size * 23 + 50) / 100;
        if (theme.family == UI::Family::HighContrast)
        {
            // The line and the text are one color there: a filled tile would hide its glyph.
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
    UI::TileStyle m_style;
};

} // namespace

class QuillPanel::Row final : public UI::Box
{
public:
    Row(Direction direction, int32_t height, std::function<void()> hover,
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

    UI::Size Measure(int32_t available_width) override
    {
        UI::Size size = UI::Box::Measure(available_width);
        size.height = std::max(size.height, Px(m_height));
        return size;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        if (m_selected)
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
    std::function<void()> m_hover;
    std::function<void()> m_click;
};

class QuillPanel::Field final : public UI::TextField
{
public:
    struct Keys
    {
        std::function<void(int delta)> move;
        std::function<void(bool alternate)> choose;
        std::function<void()> complete;
        std::function<void()> escape;
    };

    Field(UI::Window& window, Keys keys) : UI::TextField(window), m_keys(std::move(keys)) {}

    bool OnKey(const UI::KeyEvent& event) override
    {
        const uint8_t modifiers =
            event.modifiers & static_cast<uint8_t>(~UI::Mask(UI::Modifier::CapsLock));
        const uint8_t shift = UI::Mask(UI::Modifier::Shift);
        const bool plain = modifiers == 0;
        const bool press = event.action != UI::KeyAction::Release;
        switch (event.code)
        {
        case UI::KeyEnter:
        case KeypadEnter:
            if (plain || modifiers == shift)
            {
                if (event.action == UI::KeyAction::Press && m_keys.choose)
                {
                    m_keys.choose(modifiers == shift);
                }
                return true;
            }
            break;
        case KeyUp:
        case KeyDown:
            if (plain)
            {
                if (press && m_keys.move)
                {
                    m_keys.move(event.code == KeyDown ? 1 : -1);
                }
                return true;
            }
            break;
        case UI::KeyTab:
            if (plain)
            {
                if (event.action == UI::KeyAction::Press && m_keys.complete)
                {
                    m_keys.complete();
                }
                return true;
            }
            break;
        case UI::KeyEscape:
            if (plain)
            {
                if (event.action == UI::KeyAction::Press && m_keys.escape)
                {
                    m_keys.escape();
                }
                return true;
            }
            break;
        default:
            break;
        }
        return UI::TextField::OnKey(event);
    }

private:
    Keys m_keys;
};

class QuillPanel::Box final : public UI::Widget
{
public:
    Box(UI::Insets inset, UI::Size box) : m_inset(inset), m_box(box)
    {
        SetRole(UI::Role::Dialog);
        SetLabel("Quill command center");
    }

    // Header, chips, list, detail, footer.
    void SetParts(bool chips, bool detail)
    {
        m_chips = chips;
        m_detail = detail;
        InvalidateLayout();
    }

    UI::Size Measure(int32_t) override
    {
        return {m_box.width + m_inset.left + m_inset.right,
                m_box.height + m_inset.top + m_inset.bottom};
    }

    void Arrange(const UI::Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        const int32_t x = m_inset.left;
        const int32_t y = m_inset.top;
        const int32_t input = Px(QuillInputHeight);
        const int32_t footer = Px(QuillFooterHeight);
        const int32_t chips = m_chips ? Px(QuillChipsHeight) : 0;
        const int32_t main_top = y + input + chips;
        const int32_t main_height = m_box.height - input - chips - footer;
        const int32_t detail = m_detail ? Px(QuillDetailWidth) : 0;
        const UI::Rectangle rects[] = {
            {x, y, m_box.width, input},
            {x, y + input, m_box.width, Px(QuillChipsHeight)},
            {x, main_top, m_box.width - detail, main_height},
            {x + m_box.width - detail, main_top, detail, main_height},
            {x, y + m_box.height - footer, m_box.width, footer},
        };
        for (size_t index = 0; index < ChildCount() && index < 5; ++index)
        {
            Widget* child = ChildAt(index);
            child->SetVisible(index == 1 ? m_chips : index == 3 ? m_detail : true);
            if (child->Visible())
            {
                child->Arrange(rects[index]);
            }
        }
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, Scale());
        const UI::Rectangle box{m_inset.left, m_inset.top, m_box.width, m_box.height};
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Overlay, Scale()),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             false);
        canvas.FillRoundedRectangle(box, Px(UI::RadiusLarge), theme.raised);
        canvas.StrokeRoundedRectangle(box, Px(UI::RadiusLarge), BorderWidth(theme), theme.line);
        const int32_t line = Px(1);
        const int32_t input = Px(QuillInputHeight);
        const int32_t footer = Px(QuillFooterHeight);
        canvas.FillRectangle({box.x + line, box.y + input, box.width - 2 * line, line}, theme.line);
        canvas.FillRectangle(
            {box.x + line, box.y + box.height - footer, box.width - 2 * line, line}, theme.line);
        if (m_detail)
        {
            const int32_t chips = m_chips ? Px(QuillChipsHeight) : 0;
            const int32_t top = box.y + input + chips;
            canvas.FillRectangle({box.x + box.width - Px(QuillDetailWidth), top + line, line,
                                  box.height - input - chips - footer - line},
                                 theme.line);
        }
    }

private:
    UI::Insets m_inset;
    UI::Size m_box;
    bool m_chips = true;
    bool m_detail = true;
};

QuillPanel::QuillPanel(Hooks hooks) : m_hooks(std::move(hooks)) {}

QuillPanel::~QuillPanel() = default;

void QuillPanel::SetScale(int32_t scale)
{
    m_scale = scale;
}

UI::Insets QuillPanel::ShadowInset(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, scale);
    const Graphics::Rectangle area = Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
    return {-area.x, -area.y, -area.x, area.y + area.height};
}

int32_t QuillPanel::TopFor(int32_t output_height, int32_t scale)
{
    const int32_t top = (output_height * 13 + 50) / 100;
    return std::clamp(top, UI::ScalePx(TopMinimum, scale), UI::ScalePx(TopMaximum, scale));
}

UI::Size QuillPanel::BoxSize(UI::Size output, int32_t scale)
{
    const auto px = [scale](int32_t design) { return UI::ScalePx(design, scale); };
    const int32_t width = std::max(std::min(px(QuillMaxWidth), output.width - 2 * px(BoxMargin)),
                                   px(BoxMinimumWidth));
    const int32_t room = output.height - TopFor(output.height, scale) - px(BoxMargin);
    const int32_t height = std::max(std::min(px(QuillMaxHeight), room), px(BoxMinimumHeight));
    return {width, height};
}

const QuillState& QuillPanel::State() const
{
    return m_state;
}

UI::Window* QuillPanel::Surface() const
{
    return m_window;
}

const Wire::SetLayer& QuillPanel::Placement() const
{
    return m_placement;
}

UI::Size QuillPanel::BufferSize() const
{
    return m_size;
}

bool QuillPanel::IsOpen() const
{
    return m_window != nullptr;
}

void QuillPanel::Say(const std::string& line) const
{
    if (m_hooks.say)
    {
        m_hooks.say(line);
    }
}

bool QuillPanel::Open(Pools pools, std::string_view text, UI::Size output)
{
    if (m_window != nullptr)
    {
        return true;
    }
    if (output.width <= 0 || output.height <= 0 || !m_hooks.open)
    {
        return false;
    }
    m_state.SetPools(std::move(pools));
    m_state.SetText(text);
    m_box = BoxSize(output, m_scale);
    const UI::Insets inset = ShadowInset(m_scale);
    m_size = {m_box.width + inset.left + inset.right, m_box.height + inset.top + inset.bottom};
    m_placement = {};
    m_placement.layer = Wire::LayerModal;
    m_placement.edges = Wire::EdgeTop;
    m_placement.margin[1] = TopFor(output.height, m_scale);
    m_placement.inset[0] = inset.left;
    m_placement.inset[1] = inset.top;
    m_placement.inset[2] = inset.right;
    m_placement.inset[3] = inset.bottom;
    m_placement.keyboard = Wire::KeyboardWhileMapped;
    m_placement.flags = Wire::LayerDismissable | Wire::LayerScrim;
    m_placement.scrim = QuillScrim;
    m_window = m_hooks.open(m_placement, m_size);
    if (m_window == nullptr)
    {
        Say("cannot open quill");
        return false;
    }
    m_window->SetOnLayerDone([this] { Ended(); });
    Build();
    Say("quill open");
    return true;
}

void QuillPanel::Close()
{
    UI::Window* window = m_window;
    if (window == nullptr)
    {
        return;
    }
    m_window = nullptr;
    m_frame = nullptr;
    m_field = nullptr;
    m_chips = nullptr;
    m_scroll = nullptr;
    m_list = nullptr;
    m_detail = nullptr;
    m_footer = nullptr;
    m_rows.clear();
    if (m_hooks.close)
    {
        m_hooks.close(window);
    }
    Say("quill closed");
    if (m_hooks.closed)
    {
        m_hooks.closed();
    }
}

void QuillPanel::Ended()
{
    Close();
}

void QuillPanel::Refresh(Pools pools)
{
    if (m_window == nullptr)
    {
        return;
    }
    const size_t keep = m_state.Selected();
    m_state.SetPools(std::move(pools));
    m_state.Select(keep);
    Fill();
}

void QuillPanel::Build()
{
    auto frame = std::make_unique<Box>(ShadowInset(m_scale), m_box);
    m_frame = frame.get();

    Field::Keys keys;
    keys.move = [this](int delta)
    {
        m_state.Move(delta);
        ShowSelection(true);
    };
    keys.choose = [this](bool alternate) { Choose(alternate); };
    keys.complete = [this] { Complete(); };
    keys.escape = [this] { Escape(); };
    auto field = std::make_unique<Field>(*m_window, std::move(keys));
    m_field = field.get();
    field->SetBare(UI::TypeRole::Title, QuillInputHeight);
    field->SetPlaceholder("Search or type a command");
    field->SetLabel("Search or type a command");
    field->SetText(m_state.Text());
    field->SetCaret(m_state.Text().size());
    field->SetOnChanged([this] { Retext(); });
    field->SetLayout({1, UI::Align::Fill, false});

    auto header = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    header->SetSpacing(RowGap);
    header->SetPadding({HeaderPadding, 0, HeaderPadding, 0});
    auto glyph = std::make_unique<UI::GlyphView>(UI::GlyphId::Search, 22, UI::Tone::Accent);
    glyph->SetLayout({0, UI::Align::Center, false});
    header->Add(std::move(glyph));
    header->Add(std::move(field));
    auto hint = std::make_unique<UI::Label>("esc", UI::TypeRole::Body, UI::Tone::Muted);
    hint->SetLayout({0, UI::Align::Center, false});
    header->Add(std::move(hint));
    frame->Add(std::move(header));

    auto chips = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    chips->SetSpacing(ChipGap);
    chips->SetPadding({HeaderPadding - RowPadding, 0, HeaderPadding, 0});
    for (const Mode& mode : Modes)
    {
        auto chip = std::make_unique<Row>(UI::Box::Direction::Row, QuillChipsHeight - 6, nullptr,
                                          [this, prefix = std::string(mode.prefix)]
                                          {
                                              if (m_field == nullptr)
                                              {
                                                  return;
                                              }
                                              m_field->SetText(prefix);
                                              m_field->SetCaret(prefix.size());
                                              m_window->SetFocus(m_field);
                                              Retext();
                                          });
        chip->SetSpacing(4);
        chip->SetPadding({RowPadding, 0, RowPadding, 0});
        auto key = std::make_unique<UI::Label>(mode.prefix, UI::TypeRole::Mono, UI::Tone::Accent);
        key->SetLayout({0, UI::Align::Center, false});
        chip->Add(std::move(key));
        auto name = std::make_unique<UI::Label>(mode.name, UI::TypeRole::Body, UI::Tone::Muted);
        name->SetLayout({0, UI::Align::Center, false});
        chip->Add(std::move(name));
        chip->SetLayout({0, UI::Align::Center, false});
        chips->Add(std::move(chip));
    }
    m_chips = chips.get();
    frame->Add(std::move(chips));

    auto list = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    list->SetPadding({ListPadding, ListPadding, ListPadding, ListPadding});
    m_list = list.get();
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Results");
    scroll->SetScrollAxes(false, true);
    scroll->SetFocusable(false);
    scroll->SetContent(std::move(list));
    m_scroll = scroll.get();
    frame->Add(std::move(scroll));

    auto detail = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    detail->SetSpacing(8);
    detail->SetPadding({DetailPadding, DetailPadding, DetailPadding, DetailPadding});
    m_detail = detail.get();
    frame->Add(std::move(detail));

    auto footer = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    footer->SetSpacing(18);
    footer->SetPadding({HeaderPadding, 0, HeaderPadding, 0});
    m_footer = footer.get();
    frame->Add(std::move(footer));

    m_window->GetRoot().SetContent(std::move(frame));
    Fill();
    m_window->SetFocus(m_field);
}

void QuillPanel::Retext()
{
    if (m_field == nullptr)
    {
        return;
    }
    if (m_field->Text() != m_state.Text())
    {
        m_state.SetText(m_field->Text());
    }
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

void QuillPanel::Fill()
{
    if (m_frame == nullptr)
    {
        return;
    }
    const bool chips = m_state.Text().empty();
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    const bool detail = m_box.width >= px(QuillDetailMinimumBox);
    m_frame->SetParts(chips, detail);

    const int32_t list_width = m_box.width - (detail ? px(QuillDetailWidth) : 0);
    const int32_t inner = list_width - px(UI::ScrollView::Gutter) - 2 * px(ListPadding) -
                          2 * px(RowPadding) - px(RowTile) - 2 * px(RowGap);
    const int32_t name_width = inner * 55 / 100;
    const int32_t description_width = inner - name_width;

    Clear(*m_list);
    m_rows.clear();
    const auto& groups = m_state.Groups();
    for (size_t group = 0; group < groups.size(); ++group)
    {
        auto header = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        header->SetPadding({RowPadding, 6, RowPadding, 2});
        header->Add(
            std::make_unique<UI::Label>(groups[group].header, UI::TypeRole::Body, UI::Tone::Muted));
        m_list->Add(std::move(header));
        for (size_t index = 0; index < groups[group].items.size(); ++index)
        {
            const Item& item = groups[group].items[index];
            const size_t flat = m_state.FlatIndex(group, index);
            auto row = std::make_unique<Row>(
                UI::Box::Direction::Row, QuillRowHeight, [this, flat] { Select(flat); },
                [this, flat]
                {
                    m_state.Select(flat);
                    Choose(false);
                });
            row->SetSpacing(RowGap);
            row->SetPadding({RowPadding, 0, RowPadding, 0});
            auto tile = std::make_unique<Tile>(item, RowTile, UI::TileStyle::Small);
            tile->SetLayout({0, UI::Align::Center, false});
            row->Add(std::move(tile));
            const UI::Tone tone = item.enabled ? UI::Tone::Text : UI::Tone::Muted;
            auto name_slot = std::make_unique<Slot>(name_width);
            name_slot->Add(std::make_unique<UI::Label>(item.name, UI::TypeRole::Body, tone));
            name_slot->SetLayout({0, UI::Align::Center, false});
            row->Add(std::move(name_slot));
            auto description_slot = std::make_unique<Slot>(description_width);
            description_slot->Add(
                std::make_unique<UI::Label>(item.enabled ? item.description : item.disabled_reason,
                                            UI::TypeRole::Body, UI::Tone::Muted));
            description_slot->SetLayout({0, UI::Align::Center, false});
            row->Add(std::move(description_slot));
            m_rows.push_back(row.get());
            m_list->Add(std::move(row));
        }
    }
    if (groups.empty())
    {
        auto empty = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        empty->SetPadding({RowPadding, 12, RowPadding, 0});
        empty->Add(std::make_unique<UI::Label>(m_state.EmptyMessage(), UI::TypeRole::Body,
                                               UI::Tone::Muted));
        m_list->Add(std::move(empty));
    }
    m_list->InvalidateLayout();
    static_cast<UI::ScrollView*>(m_scroll)->ScrollTo(0, 0);
    ShowSelection(false);
    m_window->GetRoot().Layout();
}

void QuillPanel::ShowSelection(bool reveal)
{
    for (size_t index = 0; index < m_rows.size(); ++index)
    {
        m_rows[index]->SetSelected(index == m_state.Selected());
    }
    FillDetail();
    FillFooter();
    if (reveal && m_state.Selected() < m_rows.size())
    {
        Row* row = m_rows[m_state.Selected()];
        row->Reveal({0, 0, row->Bounds().width, row->Bounds().height});
    }
}

void QuillPanel::FillDetail()
{
    Clear(*m_detail);
    const Item* item = m_state.Current();
    if (item == nullptr)
    {
        auto note =
            std::make_unique<UI::Label>("Type to search apps, settings, files and commands.",
                                        UI::TypeRole::Body, UI::Tone::Muted);
        note->SetWrapping(true);
        m_detail->Add(std::move(note));
        m_detail->InvalidateLayout();
        return;
    }
    auto tile = std::make_unique<Tile>(*item, DetailTile, UI::TileStyle::Plain);
    tile->SetLayout({0, UI::Align::Start, false});
    m_detail->Add(std::move(tile));
    auto name = std::make_unique<UI::Label>(item->name, UI::TypeRole::Heading);
    name->SetWrapping(true);
    m_detail->Add(std::move(name));
    const std::string& description = item->enabled ? item->description : item->disabled_reason;
    if (!description.empty())
    {
        auto text = std::make_unique<UI::Label>(description, UI::TypeRole::Body, UI::Tone::Muted);
        text->SetWrapping(true);
        m_detail->Add(std::move(text));
    }
    for (const std::string& meta : item->meta)
    {
        m_detail->Add(std::make_unique<UI::Label>(meta, UI::TypeRole::Mono, UI::Tone::Muted));
    }
    // Stacked: two buttons side by side do not fit the detail pane's width.
    auto buttons = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    buttons->SetSpacing(6);
    auto go = std::make_unique<UI::PushButton>(item->verb.empty() ? "Open" : item->verb,
                                               UI::ButtonKind::Primary);
    go->SetEnabled(item->enabled);
    go->SetOnActivated([this] { Choose(false); });
    buttons->Add(std::move(go));
    if (!item->alternate.empty())
    {
        auto alternate = std::make_unique<UI::PushButton>(item->alternate);
        alternate->SetEnabled(item->enabled);
        alternate->SetOnActivated([this] { Choose(true); });
        buttons->Add(std::move(alternate));
    }
    m_detail->Add(std::move(buttons));
    m_detail->InvalidateLayout();
}

void QuillPanel::FillFooter()
{
    Clear(*m_footer);
    auto add = [this](const std::string& text)
    {
        auto label = std::make_unique<UI::Label>(text, UI::TypeRole::Body, UI::Tone::Muted);
        label->SetLayout({0, UI::Align::Center, false});
        m_footer->Add(std::move(label));
    };
    add("Up/Down Move");
    add("Enter " + m_state.Verb());
    const std::string alternate = m_state.Alternate();
    if (!alternate.empty())
    {
        add("Shift+Enter " + alternate);
    }
    add("Tab Complete");
    m_footer->InvalidateLayout();
}

void QuillPanel::Select(size_t flat)
{
    if (m_state.Select(flat))
    {
        ShowSelection(false);
    }
}

void QuillPanel::Choose(bool alternate)
{
    const Item* current = m_state.Current();
    if (current == nullptr || !current->enabled || (alternate && current->alternate.empty()))
    {
        return;
    }
    const Item item = *current;
    Say("quill run " + item.name + (alternate ? " alternate" : ""));
    Close();
    if (m_hooks.run)
    {
        m_hooks.run(item, alternate);
    }
}

void QuillPanel::Complete()
{
    const std::string text = m_state.Completion();
    if (text.empty() || m_field == nullptr)
    {
        return;
    }
    m_field->SetText(text);
    m_field->SetCaret(text.size());
    Retext();
}

void QuillPanel::Escape()
{
    if (m_state.PressEscape() == QuillState::Escape::Close)
    {
        Close();
        return;
    }
    m_field->SetText({});
    Fill();
}

} // namespace FeatherOS::Desktop::Shell
