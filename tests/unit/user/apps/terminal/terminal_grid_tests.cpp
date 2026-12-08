#include <catch2/catch_test_macros.hpp>

#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/grid_view.h"
#include "user/apps/terminal/palette.h"
#include "user/ui/render_support.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Vt = FeatherOS::Vt;
using FeatherOS::Apps::Terminal::Emulator;
using FeatherOS::Apps::Terminal::GridView;
using FeatherOS::Apps::Terminal::Palette;
using FeatherOS::Apps::Terminal::PaletteFor;

namespace
{

constexpr uint32_t Rows = 6;
constexpr uint32_t Columns = 30;

const std::string Stream =
    "$ ls --color\r\n"
    "\x1b[34mbin\x1b[0m  \x1b[32mrun\x1b[0m  \x1b[31;1mred\x1b[0m \x1b[43;30m yellow \x1b[0m "
    "\x1b[7mrev\x1b[0m\r\n"
    "plain \xc3\xa9\xe2\x82\xac text\r\n"
    "\x1b[91mbright\x1b[0m \x1b[36mcyan\x1b[0m \x1b[35mmagenta\x1b[0m\r\n"
    "\x1b[90mdim\x1b[0m \x1b[94mblue\x1b[0m\r\n"
    "last row";

struct Rig
{
    explicit Rig(UI::Theme theme_ = UI::BaseTheme(UI::ThemeId::Dusk), uint32_t rows = Rows,
                 uint32_t columns = Columns)
        : emulator(rows, columns), theme(theme_), host(GridView::SizeFor(rows, columns)),
          window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(theme);
        view = static_cast<GridView*>(
            &window.GetRoot().SetContent(std::make_unique<GridView>(emulator)));
        driver.Settle();
    }

    void Feed(const std::string& bytes)
    {
        emulator.Feed(bytes.data(), bytes.size());
    }

    void Show()
    {
        view->Update();
        driver.Settle();
    }

    Emulator emulator;
    UI::Theme theme;
    UI::OffscreenHost host;
    UI::Window window;
    UITest::Driver driver;
    GridView* view = nullptr;
};

// The rows of pixels of a window, for comparing what a repaint left alone.
std::vector<uint32_t> PixelRow(const std::vector<uint32_t>& pixels, int32_t width, int32_t y,
                               int32_t keep)
{
    const auto start = pixels.begin() + static_cast<std::ptrdiff_t>(y) * width;
    return {start, start + keep};
}

} // namespace

TEST_CASE("the palette has sixteen distinct colours in each theme", "[terminal]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::Airy, UI::ThemeId::ContrastDark,
                                 UI::ThemeId::ContrastLight})
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        const Palette palette = PaletteFor(theme);
        INFO(theme.name);
        std::set<Graphics::Color> seen;
        for (const Graphics::Color colour : palette.colours)
        {
            CHECK(colour != palette.background);
            CHECK((colour >> 24) == 0xFF);
            seen.insert(colour);
        }
        CHECK(seen.size() == 16);
        CHECK(palette.background == theme.sunken);
        CHECK(palette.foreground == theme.text);
        CHECK(palette.Foreground(0) == theme.text);
        CHECK(palette.Background(0) == theme.sunken);
        CHECK(palette.Foreground(1) == palette.colours[0]);
        CHECK(palette.Background(16) == palette.colours[15]);
        CHECK(palette.Foreground(17) == theme.text);
    }
}

TEST_CASE("the palette follows the accent for the cursor and the selection", "[terminal]")
{
    const UI::Theme blue =
        UI::WithAccent(UI::BaseTheme(UI::ThemeId::Dusk), UI::AccentId::Blue);
    const UI::Theme coral =
        UI::WithAccent(UI::BaseTheme(UI::ThemeId::Dusk), UI::AccentId::Coral);
    CHECK(PaletteFor(blue).cursor != PaletteFor(coral).cursor);
    CHECK(PaletteFor(blue).selection != PaletteFor(coral).selection);
    CHECK(PaletteFor(blue).colours[1] == PaletteFor(coral).colours[1]);
}

TEST_CASE("at 200% the grid's cell, padding and size are twice theirs", "[terminal]")
{
    UITest::UseSystemFonts();
    CHECK(GridView::CellWidth(2000) == 2 * GridView::CellWidth());
    CHECK(GridView::CellHeight(2000) == 2 * GridView::CellHeight());
    const UI::Size one = GridView::SizeFor(24, 80);
    const UI::Size two = GridView::SizeFor(24, 80, 2000);
    CHECK(two.width == 2 * one.width);
    CHECK(two.height == 2 * one.height);
    CHECK(GridView::CellsFor(two, 2000) == UI::Size{80, 24});
}

TEST_CASE("the grid's size is whole cells of the code font and fits back", "[terminal]")
{
    UITest::UseSystemFonts();
    for (const uint32_t rows : {4U, 24U, 100U})
    {
        for (const uint32_t columns : {20U, 80U, 320U})
        {
            const UI::Size size = GridView::SizeFor(rows, columns);
            const UI::Size cells = GridView::CellsFor(size);
            CHECK(cells.width == static_cast<int32_t>(columns));
            CHECK(cells.height == static_cast<int32_t>(rows));
            const UI::Size less = GridView::CellsFor({size.width - 1, size.height - 1});
            CHECK(less.width == static_cast<int32_t>(columns) - 1);
            CHECK(less.height == static_cast<int32_t>(rows) - 1);
        }
    }
    CHECK(GridView::CellsFor({0, 0}).width == 1);
}

namespace
{

struct Scene
{
    Scene() : emulator(Rows, Columns)
    {
    }

    Emulator emulator;
    Vt::Selection selection;
};

enum class Look
{
    Focused,
    Unfocused,
    ScrolledBack,
};

std::vector<UITest::SheetCell> Cells(std::vector<std::unique_ptr<Scene>>& scenes)
{
    std::vector<UITest::SheetCell> cells;
    const UI::Size size = GridView::SizeFor(Rows, Columns);
    const struct
    {
        const char* name;
        Look look;
    } looks[] = {{"focused", Look::Focused},
                 {"unfocused", Look::Unfocused},
                 {"scrolled back", Look::ScrolledBack}};
    for (const auto& entry : looks)
    {
        const Look look = entry.look;
        cells.push_back(
            {entry.name, size,
             [&scenes, look](UITest::Driver& driver)
             {
                 scenes.push_back(std::make_unique<Scene>());
                 Scene& scene = *scenes.back();
                 const std::string text = look == Look::ScrolledBack
                                              ? "one\r\ntwo\r\nthree\r\nfour\r\n" + Stream
                                              : Stream;
                 scene.emulator.Feed(text.data(), text.size());
                 auto view = std::make_unique<GridView>(scene.emulator);
                 GridView* shown = view.get();
                 driver.window.GetRoot().SetContent(std::move(view));
                 driver.Settle();
                 if (look == Look::Focused)
                 {
                     const Vt::Transcript transcript(scene.emulator.History(), scene.emulator.Screen(),
                                                     Rows, Columns);
                     const uint64_t line = transcript.ScreenLine();
                     scene.selection.Start({line + 1, 0}, Vt::Unit::Cell, transcript);
                     scene.selection.Extend({line + 1, 7}, transcript);
                     shown->SetSelection(&scene.selection);
                 }
                 if (look != Look::Unfocused)
                 {
                     driver.window.SetFocus(shown, UI::FocusSource::Keyboard);
                 }
                 if (look == Look::ScrolledBack)
                 {
                     shown->ScrollBy(3);
                 }
                 driver.Settle();
             }});
    }
    return cells;
}

} // namespace

TEST_CASE("the grid's sheets in two themes at one size", "[terminal]")
{
    UITest::UseSystemFonts();
    struct Pinned
    {
        UI::ThemeId theme;
        uint32_t pin;
    };
    const Pinned pinned[] = {{UI::ThemeId::Dusk, 0x095e77df}, {UI::ThemeId::ContrastLight, 0x05bf232e}};
    const char* dump = std::getenv("FEATHEROS_UI_DUMP");
    for (const Pinned& entry : pinned)
    {
        std::vector<std::unique_ptr<Scene>> scenes;
        const UI::Theme& theme = UI::BaseTheme(entry.theme);
        const Graphics::Surface sheet = UITest::RenderSheet(theme, Cells(scenes), 3);
        const uint32_t actual = sheet.Checksum();
        const std::filesystem::path path =
            (dump != nullptr && dump[0] != '\0' ? std::filesystem::path(dump)
                                                : std::filesystem::temp_directory_path() /
                                                      "featheros-ui-sheets") /
            (std::string("terminal-") + theme.name + ".png");
        if (dump != nullptr || actual != entry.pin)
        {
            UITest::WritePng(path, sheet);
        }
        std::ostringstream message;
        message << "sheet terminal in theme " << theme.name << ": checksum 0x" << std::hex
                << std::setw(8) << std::setfill('0') << actual << ", pinned 0x" << std::setw(8)
                << entry.pin << ", picture " << path.string();
        INFO(message.str());
        CHECK(actual == entry.pin);
    }
}

TEST_CASE("a changed cell repaints its row and nothing else", "[terminal]")
{
    UITest::UseSystemFonts();
    Rig rig;
    rig.Feed(Stream);
    rig.Show();
    const std::vector<uint32_t> before = rig.driver.Pixels();
    const int32_t width = rig.host.Compose().Width();
    rig.view->ResetPaintedCells();

    // Row 5 is the last one: the cursor stays on it.
    rig.Feed("X");
    rig.Show();
    CHECK(rig.view->PaintedCells() == Columns);
    const std::vector<uint32_t> after = rig.driver.Pixels();
    const int32_t top = GridView::Padding + 5 * GridView::CellHeight();
    for (int32_t y = 0; y < rig.host.Compose().Height(); ++y)
    {
        const bool changed_row = y >= top && y < top + GridView::CellHeight();
        if (!changed_row)
        {
            CHECK(PixelRow(before, width, y, width) == PixelRow(after, width, y, width));
        }
    }
    CHECK(before != after);
}

TEST_CASE("a cursor move repaints the two rows and a scroll all of them", "[terminal]")
{
    UITest::UseSystemFonts();
    Rig rig;
    rig.Feed(Stream);
    rig.Show();
    rig.view->ResetPaintedCells();

    rig.Feed("\x1b[2;3H");
    rig.Show();
    CHECK(rig.view->PaintedCells() == 2 * Columns);

    rig.view->ResetPaintedCells();
    rig.Feed("\x1b[2;5H");
    rig.Show();
    CHECK(rig.view->PaintedCells() == Columns);

    rig.view->ResetPaintedCells();
    rig.Feed("\x1b[6;1H\r\nmore");
    rig.Show();
    CHECK(rig.view->PaintedCells() == uint64_t{Rows} * Columns);
    CHECK(rig.emulator.History().Rows() == 1);
    CHECK(rig.view->Offset() == 0);

    rig.view->ResetPaintedCells();
    rig.Show();
    CHECK(rig.view->PaintedCells() == 0);
}

TEST_CASE("scrolled back, new output leaves the view on the same lines", "[terminal]")
{
    UITest::UseSystemFonts();
    Rig rig;
    rig.Feed("a\r\nb\r\nc\r\nd\r\ne\r\nf\r\ng\r\nh\r\n");
    rig.Show();
    REQUIRE(rig.emulator.History().Rows() == 3);
    rig.view->ScrollBy(2);
    CHECK(rig.view->Offset() == 2);
    rig.Show();
    const std::vector<uint32_t> held = rig.driver.Pixels();

    rig.Feed("i\r\nj\r\n");
    rig.Show();
    CHECK(rig.view->Offset() == 4);
    // The scrollbar's thumb moves with the longer history; the cells do not.
    const int32_t width = rig.host.Compose().Width() - GridView::ScrollbarWidth;
    const std::vector<uint32_t> now = rig.driver.Pixels();
    for (int32_t y = 0; y < rig.host.Compose().Height(); ++y)
    {
        CHECK(PixelRow(now, rig.host.Compose().Width(), y, width) ==
              PixelRow(held, rig.host.Compose().Width(), y, width));
    }

    rig.view->ScrollBy(100);
    CHECK(rig.view->Offset() == rig.emulator.History().Rows());
    rig.view->ScrollToEnd();
    CHECK(rig.view->Offset() == 0);
    rig.emulator.History().Clear();
    rig.view->ScrollBy(5);
    CHECK(rig.view->Offset() == 0);
}

TEST_CASE("a point of the widget is a position in the lines shown", "[terminal]")
{
    UITest::UseSystemFonts();
    Rig rig;
    rig.Feed("a\r\nb\r\nc\r\nd\r\ne\r\nf\r\ng\r\n");
    rig.Show();
    const int32_t cell_width = GridView::CellWidth();
    const int32_t cell_height = GridView::CellHeight();
    Vt::Position position;
    CHECK(rig.view->PositionAt({GridView::Padding + 2 * cell_width + 1,
                                GridView::Padding + 3 * cell_height + 1},
                               &position));
    const Vt::Transcript transcript(rig.emulator.History(), rig.emulator.Screen(), Rows, Columns);
    CHECK(position.line == transcript.ScreenLine() + 3);
    CHECK(position.column == 2);
    CHECK_FALSE(rig.view->PositionAt({0, 0}, &position));
    CHECK(position.line == transcript.ScreenLine());
    CHECK(position.column == 0);
    CHECK_FALSE(rig.view->PositionAt({5000, 5000}, &position));
    CHECK(position.line == transcript.ScreenLine() + Rows - 1);
    CHECK(position.column == Columns - 1);
    rig.view->ScrollBy(1);
    CHECK(rig.view->PositionAt({GridView::Padding, GridView::Padding}, &position));
    CHECK(position.line == transcript.ScreenLine() - 1);
}
