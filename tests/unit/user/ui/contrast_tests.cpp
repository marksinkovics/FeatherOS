#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/bottombar.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/navigation_stack.h"
#include "user/ui/controls/progress.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/controls/tabs.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The rule (owner, 2026-11-29; design 1.6.1): in the two high-contrast themes, whatever a control
// draws on a colour must not be that colour. For each control and state the picture is rendered
// and a region is read: the ground is the colour most pixels of the region have, the mark is the
// colour in it farthest from the ground in luminance. Text and glyphs (Floor::Text) must reach a
// contrast ratio of 4.5 to 1, computed in integers with gamma 2 for the sRGB curve; a mark whose
// two colours design 1.6 fixes (a slider's thumb ring, a progress fill, a disabled control at 45%)
// must only differ (Floor::Distinct).

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr int32_t Margin = 12;
constexpr UI::ThemeId ContrastThemes[] = {UI::ThemeId::ContrastDark, UI::ThemeId::ContrastLight};

enum class Floor
{
    Text,
    Distinct,
};

struct Probe
{
    std::string name;
    Rectangle region;
    Floor floor;
};

int64_t Luminance(uint32_t color)
{
    const int64_t red = (color >> 16) & 0xFF;
    const int64_t green = (color >> 8) & 0xFF;
    const int64_t blue = color & 0xFF;
    return 2126 * red * red + 7152 * green * green + 722 * blue * blue;
}

// (hi + k) / (lo + k) >= 4.5 with k = 0.05 of the largest luminance, scaled to integers.
bool ReachesTextRatio(uint32_t first, uint32_t second)
{
    const int64_t high = std::max(Luminance(first), Luminance(second));
    const int64_t low = std::min(Luminance(first), Luminance(second));
    const int64_t offset = Luminance(0xFFFFFF) / 20;
    return 2 * (high + offset) >= 9 * (low + offset);
}

class Rig
{
public:
    explicit Rig(UI::ThemeId id, UI::Size size = {300, 200})
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        window.SetReduceMotion(true);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Margin, Margin, Margin, Margin});
        column->SetSpacing(10);
        box = column.get();
        window.GetRoot().SetContent(std::move(column));
    }

    template <typename T>
    T& Add(std::unique_ptr<T> widget)
    {
        T& reference = *widget;
        UI::LayoutParams params;
        params.align = UI::Align::Start;
        widget->SetLayout(params);
        box->Add(std::move(widget));
        driver.Settle();
        return reference;
    }

    UI::Point Center(const UI::Widget& widget) const
    {
        const Rectangle bounds = widget.Bounds();
        return {bounds.x + bounds.width / 2, bounds.y + std::min(bounds.height, 26) / 2};
    }

    void Hover(const UI::Widget& widget)
    {
        const UI::Point point = Center(widget);
        driver.Enter(point.x, point.y);
        driver.Move(point.x, point.y);
        driver.Settle();
    }

    void Press(const UI::Widget& widget)
    {
        Hover(widget);
        const UI::Point point = Center(widget);
        driver.Press(point.x, point.y);
        driver.Settle();
    }

    // The ground and the mark of a region, or false when it holds one colour only.
    void Read(const Rectangle& region, uint32_t& ground, uint32_t& mark) const
    {
        const Graphics::Surface& surface = host.Compose();
        std::map<uint32_t, int32_t> histogram;
        for (int32_t y = region.y; y < region.y + region.height; ++y)
        {
            for (int32_t x = region.x; x < region.x + region.width; ++x)
            {
                ++histogram[surface.PixelAt(x, y) & Graphics::ColorMask];
            }
        }
        ground = 0;
        int32_t most = 0;
        for (const auto& [color, count] : histogram)
        {
            if (count > most)
            {
                most = count;
                ground = color;
            }
        }
        mark = ground;
        int64_t farthest = 0;
        for (const auto& [color, count] : histogram)
        {
            const int64_t distance = std::abs(Luminance(color) - Luminance(ground));
            if (distance > farthest)
            {
                farthest = distance;
                mark = color;
            }
        }
    }

    void Expect(const std::string& state, const Probe& probe) const
    {
        uint32_t ground = 0;
        uint32_t mark = 0;
        Read(probe.region, ground, mark);
        INFO("theme " << theme.name << ", " << state << ", " << probe.name << ": ground 0x"
                      << std::hex << ground << ", mark 0x" << mark);
        CHECK(mark != ground);
        if (probe.floor == Floor::Text)
        {
            CHECK(ReachesTextRatio(mark, ground));
        }
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
};

Rectangle Inset(const Rectangle& area, int32_t by)
{
    return {area.x + by, area.y + by, std::max(0, area.width - 2 * by),
            std::max(0, area.height - 2 * by)};
}

// The indicator of a toggle row: at the left edge, centred in the row.
Rectangle Indicator(const UI::Widget& widget, int32_t width, int32_t height, int32_t left = 0)
{
    const Rectangle bounds = widget.Bounds();
    return {bounds.x + left, bounds.y + (bounds.height - height) / 2, width, height};
}

Rectangle Absolute(const UI::Widget& widget)
{
    Rectangle area = widget.Bounds();
    for (const UI::Widget* parent = widget.Parent(); parent != nullptr; parent = parent->Parent())
    {
        area.x += parent->Bounds().x;
        area.y += parent->Bounds().y;
    }
    return area;
}

enum class Pointer
{
    Rest,
    Hover,
    Pressed,
};

const char* PointerName(Pointer state)
{
    return state == Pointer::Rest ? "rest" : state == Pointer::Hover ? "hover" : "pressed";
}

const Pointer AllPointer[] = {Pointer::Rest, Pointer::Hover, Pointer::Pressed};

void Reach(Rig& rig, const UI::Widget& widget, Pointer state)
{
    if (state == Pointer::Hover)
    {
        rig.Hover(widget);
    }
    else if (state == Pointer::Pressed)
    {
        rig.Press(widget);
    }
}

} // namespace

TEST_CASE("ui high contrast: no control draws its text or mark on its own colour", "[ui]")
{
    for (const UI::ThemeId id : ContrastThemes)
    {
        for (const UI::ButtonKind kind : {UI::ButtonKind::Default, UI::ButtonKind::Primary,
                                          UI::ButtonKind::Quiet, UI::ButtonKind::Destructive})
        {
            for (const Pointer state : AllPointer)
            {
                Rig rig(id);
                UI::PushButton& button = rig.Add(std::make_unique<UI::PushButton>("Apply", kind));
                button.SetGlyph(UI::GlyphId::Plus);
                rig.driver.Settle();
                Reach(rig, button, state);
                const std::string name =
                    "button kind " + std::to_string(static_cast<int>(kind)) + " " + PointerName(state);
                const bool white_on_bad =
                    kind == UI::ButtonKind::Destructive && state != Pointer::Rest;
                rig.Expect(name, {"label and glyph", Inset(button.Bounds(), 3),
                                  white_on_bad ? Floor::Distinct : Floor::Text});
            }
        }

        {
            Rig rig(id);
            UI::PushButton& button = rig.Add(std::make_unique<UI::PushButton>("Apply"));
            button.SetGlyph(UI::GlyphId::Plus);
            button.SetEnabled(false);
            rig.driver.Settle();
            rig.Expect("disabled button", {"label", Inset(button.Bounds(), 3), Floor::Distinct});
        }

        for (const bool checked : {false, true})
        {
            for (const Pointer state : AllPointer)
            {
                Rig rig(id);
                UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Option"));
                UI::RadioButton& radio = rig.Add(std::make_unique<UI::RadioButton>("Option"));
                UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>("Option"));
                box.SetChecked(checked);
                radio.SetChecked(checked);
                toggle.SetChecked(checked);
                rig.driver.Settle();
                const std::string name = std::string(checked ? "checked " : "unchecked ") +
                                         PointerName(state);
                Reach(rig, box, state);
                rig.Expect("check box " + name, {"box", Indicator(box, 16, 16), Floor::Text});
                rig.Expect("check box " + name,
                           {"label", {box.Bounds().x + 23, box.Bounds().y, 40, box.Bounds().height},
                            Floor::Text});
                Reach(rig, radio, state);
                rig.Expect("radio " + name, {"circle", Indicator(radio, 16, 16), Floor::Text});
                Reach(rig, toggle, state);
                rig.Expect("switch " + name, {"knob", Inset(Indicator(toggle, 14, 18, 9), 2), Floor::Text});
                rig.Expect("switch " + name,
                           {"label",
                            {toggle.Bounds().x + 39, toggle.Bounds().y, 40, toggle.Bounds().height},
                            Floor::Text});
            }
        }

        for (const size_t selected : {size_t{0}, size_t{1}})
        {
            Rig rig(id);
            UI::SegmentedControl& segments = rig.Add(std::make_unique<UI::SegmentedControl>());
            for (const char* text : {"Aaaa", "Bbbb", "Cccc"})
            {
                segments.AddItem(text);
            }
            segments.SetSelected(selected);
            rig.driver.Settle();
            const Rectangle bounds = segments.Bounds();
            const int32_t third = bounds.width / 3;
            for (int32_t item = 0; item < 3; ++item)
            {
                rig.Expect("segments, item " + std::to_string(selected) + " selected",
                           {"item " + std::to_string(item),
                            {bounds.x + item * third + 4, bounds.y + 4, third - 8, bounds.height - 8},
                            Floor::Text});
            }
        }

        for (const Pointer state : AllPointer)
        {
            Rig rig(id);
            UI::Slider& slider = rig.Add(std::make_unique<UI::Slider>());
            slider.SetRange(0, 100);
            slider.SetValue(50);
            rig.driver.Settle();
            Reach(rig, slider, state);
            rig.Expect(std::string("slider ") + PointerName(state),
                       {"track and thumb", slider.Bounds(), Floor::Distinct});
            const Rectangle bounds = slider.Bounds();
            rig.Expect(std::string("slider ") + PointerName(state),
                       {"thumb", {bounds.x + (bounds.width - 14) / 2, bounds.y + 1, 14, 14},
                        Floor::Distinct});
        }

        {
            Rig rig(id);
            UI::ProgressBar& bar = rig.Add(std::make_unique<UI::ProgressBar>());
            bar.SetValue(500);
            rig.driver.Settle();
            rig.Expect("progress", {"fill and track", bar.Bounds(), Floor::Distinct});
            bar.SetIndeterminate(true);
            rig.driver.Settle();
            rig.Expect("indeterminate progress", {"block and track", bar.Bounds(), Floor::Distinct});
        }

        for (const UI::Tone tone :
             {UI::Tone::Text, UI::Tone::Muted, UI::Tone::Accent, UI::Tone::Ok, UI::Tone::Warn,
              UI::Tone::Bad, UI::Tone::Info})
        {
            Rig rig(id);
            UI::Badge& badge = rig.Add(std::make_unique<UI::Badge>("Badge", tone));
            UI::Label& label = rig.Add(std::make_unique<UI::Label>("Label", UI::TypeRole::Body, tone));
            const std::string name = "tone " + std::to_string(static_cast<int>(tone));
            rig.Expect("badge " + name, {"text", Inset(badge.Bounds(), 3), Floor::Text});
            rig.Expect("label " + name, {"text", label.Bounds(), Floor::Text});
        }

        for (const size_t hover : {size_t{0}, size_t{1}})
        {
            Rig rig(id);
            UI::TabBar& tabs = rig.Add(std::make_unique<UI::TabBar>());
            for (const char* text : {"One", "Two", "Three"})
            {
                tabs.AddTab(text);
            }
            tabs.SetSelected(0);
            rig.driver.Settle();
            const Rectangle bounds = tabs.Bounds();
            if (hover == 1)
            {
                rig.driver.Enter(bounds.x + bounds.width / 2, bounds.y + 10);
                rig.driver.Move(bounds.x + bounds.width / 2, bounds.y + 10);
                rig.driver.Settle();
            }
            rig.Expect("tabs", {"labels", {bounds.x, bounds.y, bounds.width, bounds.height - 4},
                                Floor::Text});
        }

        for (const bool hover : {false, true})
        {
            Rig rig(id, {320, 200});
            UI::NavigationStack& stack =
                rig.Add(std::make_unique<UI::NavigationStack>(rig.window));
            stack.SetRoot("Settings", std::make_unique<UI::Label>("Root"));
            stack.Push("Network", std::make_unique<UI::Label>("Network"));
            rig.driver.Settle();
            const Rectangle back = Absolute(stack.BackButton());
            if (hover)
            {
                rig.driver.Enter(back.x + back.width / 2, back.y + back.height / 2);
                rig.driver.Move(back.x + back.width / 2, back.y + back.height / 2);
                rig.driver.Settle();
            }
            const std::string name = hover ? "navigation bar, back hovered" : "navigation bar";
            rig.Expect(name, {"back label", Inset(back, 3), Floor::Text});
            rig.Expect(name, {"title", Absolute(stack.TitleLabel()), Floor::Text});
        }

        {
            Rig rig(id, {320, 200});
            auto bar = std::make_unique<UI::Bottombar>();
            UI::Widget& label = bar->SetMiddle(
                std::make_unique<UI::Label>("3 of 12 selected", UI::TypeRole::Body, UI::Tone::Muted));
            rig.Add(std::move(bar));
            rig.Expect("bottom bar", {"status text", Absolute(label), Floor::Text});
        }

        for (const size_t selected : {size_t{0}, size_t{2}})
        {
            Rig rig(id);
            UI::ListView& list = rig.Add(std::make_unique<UI::ListView>(rig.window));
            for (const char* text : {"home", "system", "notes"})
            {
                list.AddItem(text);
            }
            list.SetSelected(selected);
            rig.driver.Settle();
            for (size_t row = 0; row < 3; ++row)
            {
                const Rectangle area = list.RowRectangle(row);
                rig.Expect("list, row " + std::to_string(selected) + " selected",
                           {"row " + std::to_string(row),
                            {list.Bounds().x + area.x + 4, list.Bounds().y + area.y + 3,
                             area.width - 8, area.height - 6},
                            Floor::Text});
            }
        }

        {
            Rig rig(id);
            auto scroll = std::make_unique<UI::ScrollView>();
            scroll->SetPreferredSize({120, 80});
            auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
            for (int32_t row = 0; row < 12; ++row)
            {
                column->Add(std::make_unique<UI::Label>("Row " + std::to_string(row)));
            }
            scroll->SetContent(std::move(column));
            UI::ScrollView& view = rig.Add(std::move(scroll));
            const Rectangle bounds = view.Bounds();
            rig.Expect("scroll bar",
                       {"thumb",
                        {bounds.x + view.ViewportSize().width, bounds.y, UI::ScrollView::Gutter,
                         view.ViewportSize().height},
                        Floor::Text});
        }

        for (const int32_t variant : {0, 1, 2, 3})
        {
            Rig rig(id);
            UI::TextField& field = rig.Add(std::make_unique<UI::TextField>(rig.window));
            field.SetPreferredWidth(140);
            if (variant == 0)
            {
                field.SetPlaceholder("Name");
            }
            else
            {
                field.SetText("Hello");
            }
            if (variant == 2)
            {
                field.SetError("Not allowed");
            }
            if (variant == 3)
            {
                rig.driver.KeyFocus(true);
                rig.driver.Tap(UI::KeyTab);
                field.SelectAll();
            }
            rig.driver.Settle();
            const Rectangle bounds = field.Bounds();
            rig.Expect("text field " + std::to_string(variant),
                       {"text", {bounds.x + 4, bounds.y + 4, 120, 18}, Floor::Text});
            if (variant == 2)
            {
                rig.Expect("text field error",
                           {"message", {bounds.x, bounds.y + 27, bounds.width, bounds.height - 27},
                            Floor::Text});
            }
        }

        {
            // Table: the titles, and each state of a row: at rest, under the pointer, selected,
            // and both.
            for (const int32_t state : {0, 1, 2, 3})
            {
                Rig rig(id, {340, 220});
                UI::TableView& table = rig.Add(std::make_unique<UI::TableView>());
                table.AddColumn("Name");
                table.AddColumn("PID", UI::TableView::ColumnKind::Number);
                table.AddColumn("Memory", UI::TableView::ColumnKind::Number);
                for (const char* name : {"init", "shell", "httpd", "notes"})
                {
                    table.AddRow({name, "27", "9.9 MB"});
                }
                table.SortBy(1, state % 2 == 0);
                if (state >= 2)
                {
                    table.SetSelected(table.RowAtPosition(2));
                }
                rig.driver.Settle();
                if (state == 1 || state == 3)
                {
                    const Rectangle row = table.RowRectangle(2);
                    rig.driver.Enter(table.Bounds().x + 30, table.Bounds().y + row.y + 8);
                    rig.driver.Move(table.Bounds().x + 30, table.Bounds().y + row.y + 8);
                    rig.driver.Settle();
                }
                const Rectangle bounds = table.Bounds();
                const std::string name = "table state " + std::to_string(state);
                rig.Expect(name, {"titles", {bounds.x, bounds.y + 2, bounds.width, 21}, Floor::Text});
                for (size_t position = 0; position < 4; ++position)
                {
                    const Rectangle row = table.RowRectangle(position);
                    rig.Expect(name, {"row " + std::to_string(position),
                                      {bounds.x, bounds.y + row.y + 2, row.width, row.height - 4},
                                      Floor::Text});
                }
            }
        }

        for (const int32_t state : {0, 1, 2, 3})
        {
            // Icon grid: a glyph in accent, one in muted and a label, at rest, hovered, selected
            // and both.
            Rig rig(id, {300, 240});
            UI::IconGrid& grid = rig.Add(std::make_unique<UI::IconGrid>());
            grid.AddItem("home", UI::GlyphId::Folder);
            grid.AddItem("notes.txt", UI::GlyphId::File, UI::IconGrid::Tone::Muted);
            if (state >= 2)
            {
                grid.SetSelected(state == 2 ? 0 : 1);
            }
            rig.driver.Settle();
            if (state == 1 || state == 3)
            {
                const Rectangle cell = grid.CellRectangle(state == 1 ? 0 : 1);
                rig.driver.Enter(grid.Bounds().x + cell.x + 5, grid.Bounds().y + cell.y + 40);
                rig.driver.Move(grid.Bounds().x + cell.x + 5, grid.Bounds().y + cell.y + 40);
                rig.driver.Settle();
            }
            const std::string name = "icon grid state " + std::to_string(state);
            for (size_t index = 0; index < 2; ++index)
            {
                const Rectangle cell = grid.CellRectangle(index);
                const int32_t left = grid.Bounds().x + cell.x;
                const int32_t top = grid.Bounds().y + cell.y;
                rig.Expect(name, {"glyph " + std::to_string(index),
                                  {left + (cell.width - 32) / 2, top + 6, 32, 32}, Floor::Text});
                rig.Expect(name, {"label " + std::to_string(index),
                                  {left + 2, top + 41, cell.width - 4, 16}, Floor::Text});
            }
        }

        for (const int32_t variant : {0, 1, 2, 3})
        {
            // Text area: the text, the placeholder, the text on the selection, a disabled area.
            Rig rig(id, {300, 200});
            UI::TextArea& area = rig.Add(std::make_unique<UI::TextArea>(rig.window));
            area.SetPreferredWidth(200);
            if (variant == 0)
            {
                area.SetPlaceholder("Write a note");
            }
            else
            {
                area.SetText("Ideas for the desktop\nsecond line of text");
            }
            if (variant == 2)
            {
                rig.driver.KeyFocus(true);
                REQUIRE(rig.window.SetFocus(&area, UI::FocusSource::Keyboard));
                area.SetCaret(6);
                area.SetCaret(9, true);
            }
            if (variant == 3)
            {
                area.SetEnabled(false);
            }
            rig.driver.Settle();
            const Rectangle bounds = area.Bounds();
            if (variant == 2)
            {
                rig.Expect("text area selection", {"selected word", {bounds.x + 9 + 29, bounds.y + 4, 22, 16},
                                                   Floor::Text});
            }
            rig.Expect("text area " + std::to_string(variant),
                       {"text", {bounds.x + 9, bounds.y + 4, 60, 16},
                        variant == 3 ? Floor::Distinct : Floor::Text});
        }
    }
}
