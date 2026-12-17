#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyKeypadEnter = 96;
constexpr uint8_t Control = UI::Mask(UI::Modifier::Control);

constexpr int32_t Origin = 20;
constexpr int32_t HeaderHeight = 25;
constexpr int32_t RowHeight = 22;
constexpr size_t None = UI::TableView::None;

using Row = std::vector<std::string>;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

const std::vector<Row>& Processes()
{
    static const std::vector<Row> rows = {
        {"init", "1", "0.1", "4.2 MB"},   {"shell", "12", "3.5", "12.0 MB"},
        {"httpd", "27", "0.0", "9.9 MB"}, {"Notes", "31", "1.25", "7.1 MB"},
        {"cron", "9", "0.0", "1.0 MB"},   {"zsh", "100", "2.5", "3 MB"},
    };
    return rows;
}

// A window with one table in a column at (20, 20), as wide as the window less the margins.
class Rig
{
public:
    explicit Rig(UI::ThemeId id = UI::ThemeId::Dusk, UI::Size size = {320, 240},
                 int32_t visible_rows = 6)
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        box = column.get();
        auto made = std::make_unique<UI::TableView>();
        table = made.get();
        table->SetVisibleRows(visible_rows);
        column->Add(std::move(made));
        window.GetRoot().SetContent(std::move(column));
    }

    void Columns()
    {
        table->AddColumn("Name");
        table->AddColumn("PID", UI::TableView::ColumnKind::Number);
        table->AddColumn("CPU", UI::TableView::ColumnKind::Number);
        table->AddColumn("Memory", UI::TableView::ColumnKind::Number);
    }

    void Fill(const std::vector<Row>& rows = Processes())
    {
        if (table->ColumnCount() == 0)
        {
            Columns();
        }
        for (const Row& row : rows)
        {
            table->AddRow(row);
        }
        driver.Settle();
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    // A point of the table's coordinates in the window's.
    UI::Point At(int32_t x, int32_t y) const
    {
        const Rectangle bounds = table->Bounds();
        return {bounds.x + x, bounds.y + y};
    }

    // The window rectangle of a shown row.
    Rectangle RowRect(size_t position) const
    {
        const Rectangle row = table->RowRectangle(position);
        const UI::Point at = At(row.x, row.y);
        return {at.x, at.y, row.width, row.height};
    }

    void ClickRow(size_t position, int32_t x = 20, uint8_t modifiers = 0)
    {
        const Rectangle row = RowRect(position);
        driver.Advance(500);
        driver.Click(row.x + x, row.y + row.height / 2, modifiers);
        driver.Settle();
    }

    void ClickHeader(size_t column)
    {
        const Rectangle cell = table->HeaderRectangle(column);
        const UI::Point at = At(cell.x + cell.width / 2, cell.height / 2);
        driver.Advance(500);
        driver.Click(at.x, at.y);
        driver.Settle();
    }

    // The shown order, as row indices.
    std::vector<size_t> Order() const
    {
        std::vector<size_t> order;
        for (size_t position = 0; position < table->RowCount(); ++position)
        {
            order.push_back(table->RowAtPosition(position));
        }
        return order;
    }

    // The cell texts of the first column in the shown order.
    std::vector<std::string> Names() const
    {
        std::vector<std::string> names;
        for (const size_t row : Order())
        {
            names.push_back(table->Cell(row, 0));
        }
        return names;
    }

    void ExpectCleanPaint()
    {
        driver.Settle();
        const std::vector<uint32_t> incremental = driver.Pixels();
        window.GetRoot().InvalidateAll();
        driver.Settle();
        REQUIRE(driver.Pixels() == incremental);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
    UI::TableView* table = nullptr;
};

// Whether what `draw` paints on a canvas over `background` gives the pixels the window has in
// `region`: the text in the table is exactly what Canvas draws.
template <typename Host>
bool DrawnLike(const Host& rig, const Rectangle& region, uint32_t background,
               const std::function<void(Graphics::Canvas&)>& draw)
{
    Graphics::Surface reference(region.width, region.height);
    reference.Fill(background | 0xFF000000U);
    Graphics::Canvas canvas(reference);
    canvas.Translate(-region.x, -region.y);
    draw(canvas);
    for (int32_t y = 0; y < region.height; ++y)
    {
        for (int32_t x = 0; x < region.width; ++x)
        {
            if (Rgb(reference.PixelAt(x, y)) != rig.Pixel(region.x + x, region.y + y))
            {
                return false;
            }
        }
    }
    return true;
}

// The leftmost and rightmost columns of `region` with a pixel that is not `background`.
bool InkSpan(const Rig& rig, const Rectangle& region, uint32_t background, int32_t* left,
             int32_t* right)
{
    bool found = false;
    for (int32_t x = region.x; x < region.x + region.width; ++x)
    {
        for (int32_t y = region.y; y < region.y + region.height; ++y)
        {
            if (rig.Pixel(x, y) != background)
            {
                if (!found)
                {
                    *left = x;
                }
                *right = x;
                found = true;
                break;
            }
        }
    }
    return found;
}

// The widths the rule gives: the widest of the title (with a space and an arrow) and the cells,
// plus 16, shared out in proportion with the odd pixels to the first columns.
std::vector<int32_t> ExpectedWidths(const UI::TableView& table, int32_t total)
{
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Graphics::Font& mono = UI::FontOf(UI::TypeRole::Mono);
    std::vector<int64_t> natural;
    for (size_t column = 0; column < table.ColumnCount(); ++column)
    {
        int64_t widest =
            body.MeasureText(table.ColumnTitle(column).c_str()) + body.Advance(U' ') +
            std::max(body.MeasureText("\xE2\x86\x91"), body.MeasureText("\xE2\x86\x93"));
        const Graphics::Font& font = column == 0 ? body : mono;
        for (size_t row = 0; row < table.RowCount(); ++row)
        {
            widest = std::max<int64_t>(widest, font.MeasureText(table.Cell(row, column).c_str()));
        }
        natural.push_back(widest + 16);
    }
    const int64_t sum = std::accumulate(natural.begin(), natural.end(), int64_t{0});
    std::vector<int32_t> widths;
    int64_t given = 0;
    for (const int64_t width : natural)
    {
        widths.push_back(static_cast<int32_t>(total * width / sum));
        given += widths.back();
    }
    for (size_t column = 0; given < total; column = (column + 1) % widths.size(), ++given)
    {
        ++widths[column];
    }
    return widths;
}

} // namespace

TEST_CASE("ui table size: a header over rows, as tall as asked for", "[ui]")
{
    Rig rig;
    rig.Fill();
    CHECK(rig.table->GetRole() == UI::Role::Table);
    CHECK(UI::TableView::HeaderHeight() == HeaderHeight);
    CHECK(UI::TableView::RowHeight() == RowHeight);
    CHECK(rig.table->Bounds().height == HeaderHeight + 6 * RowHeight);
    CHECK(rig.table->Bounds().width == 280);
    CHECK(rig.table->ChildCount() == 1);
    rig.table->SetVisibleRows(3);
    rig.driver.Settle();
    CHECK(rig.table->Bounds().height == HeaderHeight + 3 * RowHeight);
    const std::vector<int32_t> widths = rig.table->ColumnWidths();
    CHECK(std::accumulate(widths.begin(), widths.end(), 0) ==
          rig.table->Scroller().ViewportSize().width);
}

TEST_CASE("ui table look: a raised header over a 1 px line, first column left, the rest right",
          "[ui]")
{
    Rig rig;
    rig.Fill();
    const UI::Theme& theme = rig.theme;
    const UI::Point inside = rig.At(2, 2);
    CHECK(rig.Pixel(inside.x, inside.y) == Rgb(theme.raised));
    const UI::Point line = rig.At(100, HeaderHeight - 1);
    CHECK(rig.Pixel(line.x, line.y) == Rgb(theme.line));
    const UI::Point row = rig.At(100, HeaderHeight + 1);
    CHECK(rig.Pixel(row.x, row.y) == Rgb(theme.surface));
    const std::vector<int32_t> widths = rig.table->ColumnWidths();
    // The cells are padded 8 and aligned: the first column's ink starts at its padding, the
    // others' end at theirs.
    int32_t left = 0;
    int32_t right = 0;
    int32_t x = 0;
    for (size_t column = 0; column < widths.size(); ++column)
    {
        const UI::Point cell = rig.At(x, HeaderHeight + 1);
        const Rectangle region{cell.x, cell.y, widths[column], RowHeight - 2};
        REQUIRE(InkSpan(rig, region, Rgb(theme.surface), &left, &right));
        if (column == 0)
        {
            CHECK(left - cell.x >= 8);
            CHECK(left - cell.x <= 11);
        }
        else
        {
            CHECK(cell.x + widths[column] - 8 - right >= 0);
            CHECK(cell.x + widths[column] - 8 - right <= 3);
        }
        x += widths[column];
    }
    // The titles are muted.
    bool muted = false;
    for (int32_t py = 0; py < HeaderHeight - 1 && !muted; ++py)
    {
        for (int32_t px = 0; px < 280 && !muted; ++px)
        {
            const UI::Point at = rig.At(px, py);
            muted = rig.Pixel(at.x, at.y) == Rgb(theme.muted);
        }
    }
    CHECK(muted);
}

TEST_CASE("ui table sets Number columns in mono-16 and the others in sans-16", "[ui]")
{
    Rig rig;
    rig.Fill();
    const std::vector<int32_t> widths = rig.table->ColumnWidths();
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Graphics::Font& mono = UI::FontOf(UI::TypeRole::Mono);
    const uint32_t surface = Rgb(rig.theme.surface);
    // Row 3's PID at the right of the second column's cell.
    const Rectangle row = rig.RowRect(3);
    const int32_t cell_x = row.x + widths[0];
    const std::string text = rig.table->Cell(3, 1);
    const Rectangle region{cell_x, row.y, widths[1], RowHeight};
    const auto draw = [&](const Graphics::Font& font)
    {
        return [&, text](Graphics::Canvas& canvas)
        {
            canvas.DrawText(font, cell_x + widths[1] - 8 - font.MeasureText(text.c_str()),
                            row.y + (RowHeight - font.LineHeight()) / 2, text.c_str(),
                            rig.theme.text);
        };
    };
    CHECK(DrawnLike(rig, region, surface, draw(mono)));
    CHECK_FALSE(DrawnLike(rig, region, surface, draw(body)));
    // The first column is sans.
    const std::string name = rig.table->Cell(3, 0);
    const Rectangle first{row.x, row.y, widths[0], RowHeight};
    CHECK(DrawnLike(rig, first, surface,
                    [&](Graphics::Canvas& canvas)
                    {
                        canvas.DrawText(body, row.x + 8, row.y + (RowHeight - 16) / 2,
                                        name.c_str(), rig.theme.text);
                    }));
}

TEST_CASE("ui table column widths: natural widths shared in proportion, cells cut with an ellipsis",
          "[ui]")
{
    for (const int32_t window_width : {160, 240, 320, 520, 900})
    {
        Rig rig(UI::ThemeId::Dusk, {window_width, 240});
        rig.Fill();
        const int32_t viewport = rig.table->Scroller().ViewportSize().width;
        const std::vector<int32_t> widths = rig.table->ColumnWidths();
        CHECK(widths == ExpectedWidths(*rig.table, viewport));
        CHECK(std::accumulate(widths.begin(), widths.end(), 0) == viewport);
    }
    // Too narrow for a cell: it ends in an ellipsis, drawn as Canvas draws one.
    Rig narrow(UI::ThemeId::Dusk, {150, 240});
    narrow.Fill({{"a very long process name indeed", "1", "0.0", "1 MB"}});
    const std::vector<int32_t> widths = narrow.table->ColumnWidths();
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Rectangle row = narrow.RowRect(0);
    const std::string text = narrow.table->Cell(0, 0);
    REQUIRE(body.MeasureText(text.c_str()) > widths[0] - 16);
    CHECK(DrawnLike(narrow, {row.x, row.y, widths[0], RowHeight}, Rgb(narrow.theme.surface),
                    [&](Graphics::Canvas& canvas)
                    {
                        canvas.DrawTextEllipsis(body, {row.x + 8, row.y + 3, widths[0] - 16, 16},
                                                text.c_str(), narrow.theme.text);
                    }));
}

TEST_CASE("ui table: a click on a title sorts, again reverses, and the title shows an arrow",
          "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<std::pair<size_t, bool>> sorts;
    rig.table->SetOnSorted([&](size_t column, bool ascending)
                           { sorts.push_back({column, ascending}); });
    CHECK(rig.table->SortColumn() == None);
    CHECK(rig.Names() ==
          std::vector<std::string>{"init", "shell", "httpd", "Notes", "cron", "zsh"});
    const std::vector<uint32_t> before = rig.driver.Pixels();
    rig.ClickHeader(0);
    CHECK(rig.table->SortColumn() == 0);
    CHECK(rig.table->SortAscending());
    // Bytes with ASCII folded: "Notes" among the n's.
    CHECK(rig.Names() ==
          std::vector<std::string>{"cron", "httpd", "init", "Notes", "shell", "zsh"});
    CHECK(rig.driver.Pixels() != before);
    rig.ClickHeader(0);
    CHECK_FALSE(rig.table->SortAscending());
    CHECK(rig.Names() ==
          std::vector<std::string>{"zsh", "shell", "Notes", "init", "httpd", "cron"});
    // Another column starts ascending again; numbers compare as numbers.
    rig.ClickHeader(1);
    CHECK(rig.table->SortColumn() == 1);
    CHECK(rig.table->SortAscending());
    CHECK(rig.Names() ==
          std::vector<std::string>{"init", "cron", "shell", "httpd", "Notes", "zsh"});
    rig.ClickHeader(1);
    CHECK(rig.Names() ==
          std::vector<std::string>{"zsh", "Notes", "httpd", "shell", "cron", "init"});
    CHECK(sorts == std::vector<std::pair<size_t, bool>>{{0, true}, {0, false}, {1, true}, {1, false}});
    // The arrow is part of the title, drawn as text: U+2191 ascending, U+2193 descending.
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Rectangle cell = rig.table->HeaderRectangle(1);
    const UI::Point at = rig.At(cell.x, 0);
    for (const bool ascending : {false, true})
    {
        rig.table->SortBy(1, ascending);
        rig.driver.Settle();
        const std::string title =
            std::string("PID") + (ascending ? " \xE2\x86\x91" : " \xE2\x86\x93");
        CHECK(DrawnLike(rig, {at.x, at.y, cell.width, HeaderHeight - 1}, Rgb(rig.theme.raised),
                        [&](Graphics::Canvas& canvas)
                        {
                            canvas.DrawText(body,
                                            at.x + cell.width - 8 - body.MeasureText(title.c_str()),
                                            at.y + 4, title.c_str(), rig.theme.muted);
                        }));
    }
    rig.table->SortBy(UI::TableView::None, true);
    rig.driver.Settle();
    CHECK(rig.Names() ==
          std::vector<std::string>{"init", "shell", "httpd", "Notes", "cron", "zsh"});
    CHECK(rig.table->SortColumn() == None);
}

TEST_CASE("ui table sorts stably in both directions and numbers as numbers", "[ui]")
{
    Rig rig;
    rig.table->AddColumn("Group");
    rig.table->AddColumn("Value", UI::TableView::ColumnKind::Number);
    for (const Row& row :
         std::vector<Row>{{"a", "10"}, {"b", "9"},  {"c", "10"}, {"d", "n/a"}, {"e", "9.5"},
                          {"f", "-3"}, {"g", "10"}, {"h", "-"},  {"i", "1e3"}, {"j", "9"}})
    {
        rig.table->AddRow(row);
    }
    rig.driver.Settle();
    const auto letters = [&]
    {
        std::string order;
        for (const size_t row : rig.Order())
        {
            order += rig.table->Cell(row, 0);
        }
        return order;
    };
    rig.table->SortBy(1, true);
    // A cell with no number sorts before every number; "1e3" is 1, its tail a unit.
    CHECK(letters() == "dhfibjeacg");
    rig.table->SortBy(1, false);
    // Descending is not the reverse: ties keep the order the rows were added in.
    CHECK(letters() == "acgebjifdh");
    rig.table->SortBy(0, false);
    CHECK(rig.table->Cell(rig.table->RowAtPosition(0), 0) == "j");
    CHECK(rig.table->PositionOf(0) == 9);
}

TEST_CASE("ui table with the order kept only shows the arrow and reports the click", "[ui]")
{
    Rig rig;
    rig.table->AddColumn("Group");
    rig.table->AddColumn("Value");
    for (const Row& row : std::vector<Row>{{"c", "1"}, {"a", "3"}, {"b", "2"}})
    {
        rig.table->AddRow(row);
    }
    rig.table->SetOrderKept(true);
    rig.driver.Settle();
    size_t reported = None;
    bool ascending = false;
    rig.table->SetOnSorted(
        [&](size_t column, bool up)
        {
            reported = column;
            ascending = up;
        });
    rig.table->SortBy(1, true);
    CHECK(rig.table->PositionOf(0) == 0);
    CHECK(rig.table->PositionOf(1) == 1);
    CHECK(rig.table->SortColumn() == 1);
    const Rectangle title = rig.table->HeaderRectangle(0);
    rig.driver.Click(Origin + title.x + 4, Origin + title.y + 4);
    CHECK(reported == 0);
    CHECK(ascending);
    CHECK(rig.table->PositionOf(0) == 0);
    CHECK(rig.table->PositionOf(1) == 1);
    CHECK(rig.table->SortColumn() == 0);
}

TEST_CASE("ui table row icons draw before the first column's text and a muted row is dimmer",
          "[ui]")
{
    LoadTestArt();
    Rig rig;
    rig.table->AddColumn("Name");
    rig.table->AddRow({"folder"});
    rig.table->AddRow({"plain"});
    rig.driver.Settle();
    const auto strip = [&](int32_t row)
    {
        std::vector<uint32_t> pixels;
        for (int32_t x = 0; x < 40; ++x)
        {
            pixels.push_back(Rgb(rig.Pixel(Origin + x, Origin + HeaderHeight + row * RowHeight + 11)));
        }
        return pixels;
    };
    const std::vector<uint32_t> bare = strip(0);
    rig.table->SetRowIcon(0, UI::GlyphId::Folder, false);
    rig.driver.Settle();
    const std::vector<uint32_t> iconed = strip(0);
    CHECK(iconed != bare);
    rig.table->SetRowIcon(0, UI::GlyphId::Folder, true);
    rig.driver.Settle();
    CHECK(strip(0) != iconed);
    rig.table->SetRowIcon(9, UI::GlyphId::File, false);
    rig.table->SetDropRow(1);
    rig.driver.Settle();
    rig.table->SetDropRow(UI::TableView::None);
    CHECK(rig.table->RowCount() == 2);
}

TEST_CASE("ui table sorting matches a model over random rows and both directions", "[ui]")
{
    std::mt19937 random(6);
    Rig rig;
    rig.table->AddColumn("Text");
    rig.table->AddColumn("Number", UI::TableView::ColumnKind::Number);
    std::vector<Row> rows;
    for (int index = 0; index < 300; ++index)
    {
        Row row;
        std::string text;
        for (uint32_t count = 0; count < 1 + random() % 3; ++count)
        {
            text += static_cast<char>((random() % 2 == 0 ? 'a' : 'A') + static_cast<char>(random() % 4));
        }
        row.push_back(text);
        row.push_back(random() % 5 == 0 ? "x" : std::to_string(static_cast<int>(random() % 30) - 10));
        rows.push_back(row);
        rig.table->AddRow(row);
    }
    rig.driver.Settle();
    const auto lower = [](std::string text)
    {
        for (char& c : text)
        {
            c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 0x20) : c;
        }
        return text;
    };
    for (const bool ascending : {true, false})
    {
        std::vector<size_t> model(rows.size());
        std::iota(model.begin(), model.end(), size_t{0});
        std::stable_sort(model.begin(), model.end(),
                         [&](size_t a, size_t b)
                         {
                             return ascending ? lower(rows[a][0]) < lower(rows[b][0])
                                              : lower(rows[a][0]) > lower(rows[b][0]);
                         });
        rig.table->SortBy(0, ascending);
        CHECK(rig.Order() == model);
        const auto key = [&](size_t row)
        { return rows[row][1] == "x" ? INT64_MIN : std::stoll(rows[row][1]); };
        std::iota(model.begin(), model.end(), size_t{0});
        std::stable_sort(model.begin(), model.end(),
                         [&](size_t a, size_t b)
                         { return ascending ? key(a) < key(b) : key(a) > key(b); });
        rig.table->SortBy(1, ascending);
        CHECK(rig.Order() == model);
    }
}

TEST_CASE("ui table selection: a click, the on_accent text, and it follows its row through a sort",
          "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<size_t> changes;
    rig.table->SetOnChanged([&](size_t row) { changes.push_back(row); });
    rig.ClickRow(2);
    CHECK(rig.table->Selected() == 2);
    CHECK(changes == std::vector<size_t>{2});
    CHECK(rig.window.Focus() == rig.table);
    const Rectangle row = rig.RowRect(2);
    // Accent across the whole width, even past the last column, text in on_accent.
    CHECK(rig.Pixel(row.x + 1, row.y + 1) == Rgb(rig.theme.accent));
    CHECK(rig.Pixel(row.x + row.width - 2, row.y + RowHeight - 2) == Rgb(rig.theme.accent));
    bool on_accent = false;
    for (int32_t y = row.y; y < row.y + RowHeight; ++y)
    {
        for (int32_t x = row.x; x < row.x + row.width; ++x)
        {
            on_accent = on_accent || rig.Pixel(x, y) == Rgb(rig.theme.on_accent);
        }
    }
    CHECK(on_accent);
    // A second click on it changes nothing; the program's SetSelected calls nothing.
    rig.ClickRow(2);
    rig.table->SetSelected(4);
    CHECK(changes == std::vector<size_t>{2});
    CHECK(rig.table->Selected() == 4);
    // The selection is the row, so a sort moves it with the row.
    rig.table->SetSelected(0);
    rig.ClickHeader(0);
    CHECK(rig.table->Selected() == 0);
    CHECK(rig.table->PositionOf(0) == 2);
    CHECK(rig.Pixel(rig.RowRect(2).x + 1, rig.RowRect(2).y + 1) == Rgb(rig.theme.accent));
    CHECK(rig.Pixel(rig.RowRect(0).x + 1, rig.RowRect(0).y + 1) == Rgb(rig.theme.surface));
    // Out of range clears it.
    rig.table->SetSelected(100);
    CHECK(rig.table->Selected() == None);
    // A click below the last row takes the focus and keeps the selection.
    rig.table->SetSelected(1);
    rig.table->SetVisibleRows(8);
    rig.driver.Settle();
    const Rectangle empty = rig.RowRect(7);
    rig.driver.Click(empty.x + 10, empty.y + 5);
    CHECK(rig.table->Selected() == 1);
}

TEST_CASE("ui table: Enter and a double click activate", "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<size_t> activated;
    rig.table->SetOnActivated([&](size_t row) { activated.push_back(row); });
    rig.ClickRow(3);
    rig.driver.Click(rig.RowRect(3).x + 20, rig.RowRect(3).y + 10);
    CHECK(activated == std::vector<size_t>{3});
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated == std::vector<size_t>{3, 3});
    rig.driver.Tap(KeyKeypadEnter);
    CHECK(activated.size() == 3);
    // Not with a modifier, and not with nothing selected.
    rig.driver.Tap(UI::KeyEnter, Control);
    CHECK(activated.size() == 3);
    rig.table->SetSelected(None);
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated.size() == 3);
}

TEST_CASE("ui table keys move through the shown order", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.table->SortBy(0, true);
    rig.driver.Settle();
    REQUIRE(rig.window.SetFocus(rig.table, UI::FocusSource::Keyboard));
    // From nothing: Down is the first shown, Up the last.
    rig.driver.Tap(KeyDown);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 0);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 2);
    rig.driver.Tap(KeyUp);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 1);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    rig.driver.Tap(KeyDown);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    rig.driver.Tap(KeyHome);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 0);
    rig.driver.Tap(KeyUp);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 0);
    rig.table->SetSelected(None);
    rig.driver.Tap(KeyUp);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    // Page keys: the rows that show (6 here, so a page is the whole table).
    rig.driver.Tap(KeyPageUp);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 0);
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    // Not with Control, and not for letters; the sideways arrows move the header's current column
    // (Y1b) and leave the selection alone.
    rig.driver.Tap(KeyUp, Control);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    CHECK(rig.table->OnKey({KeyLeft, UI::KeyAction::Press, 0}));
    CHECK(rig.table->OnKey({KeyRight, UI::KeyAction::Press, 0}));
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 5);
    CHECK_FALSE(rig.table->OnText(U'a'));
}

TEST_CASE("ui table: a selection by key is revealed, the header stays", "[ui]")
{
    Rig rig(UI::ThemeId::Dusk, {320, 240}, 4);
    rig.table->AddColumn("Name");
    rig.table->AddColumn("N", UI::TableView::ColumnKind::Number);
    for (int index = 0; index < 60; ++index)
    {
        rig.table->AddRow({"row" + std::to_string(index), std::to_string(index)});
    }
    rig.driver.Settle();
    REQUIRE(rig.window.SetFocus(rig.table, UI::FocusSource::Keyboard));
    const std::vector<uint32_t> before = rig.driver.Pixels();
    rig.driver.Tap(KeyEnd);
    const UI::ScrollView& scroll = rig.table->Scroller();
    CHECK(scroll.OffsetY() == scroll.ContentSize().height - scroll.ViewportSize().height);
    // The header's pixels did not move: it is outside the scrolled part.
    for (int32_t y = 0; y < HeaderHeight; ++y)
    {
        for (int32_t x = 0; x < 280; ++x)
        {
            const UI::Point at = rig.At(x, y);
            REQUIRE(rig.Pixel(at.x, at.y) ==
                    Rgb(before[static_cast<size_t>(at.y) * 320 + static_cast<size_t>(at.x)]));
        }
    }
    // Down from the top by one row at a time keeps the selection inside the viewport.
    rig.driver.Tap(KeyHome);
    for (int step = 0; step < 20; ++step)
    {
        rig.driver.Tap(KeyDown);
        const Rectangle row = rig.table->RowRectangle(rig.table->PositionOf(rig.table->Selected()));
        CHECK(row.y >= HeaderHeight);
        CHECK(row.y + row.height <= HeaderHeight + scroll.ViewportSize().height);
    }
    CHECK(scroll.OffsetY() > 0);
}

TEST_CASE("ui table: the row under the pointer is raised, not the selected one, not the header",
          "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.ClickRow(1);
    const Rectangle row = rig.RowRect(3);
    rig.driver.Enter(row.x + 30, row.y + 5);
    rig.driver.Move(row.x + 30, row.y + 5);
    rig.driver.Settle();
    CHECK(rig.Pixel(row.x + row.width - 2, row.y + 2) == Rgb(rig.theme.raised));
    // The selected row stays accent under the pointer.
    const Rectangle selected = rig.RowRect(1);
    rig.driver.Move(selected.x + 30, selected.y + 5);
    rig.driver.Settle();
    CHECK(rig.Pixel(selected.x + selected.width - 2, selected.y + 2) == Rgb(rig.theme.accent));
    CHECK(rig.Pixel(row.x + row.width - 2, row.y + 2) == Rgb(rig.theme.surface));
    // Over the header, no row is raised; the pointer leaving clears the hover.
    rig.driver.Move(row.x + 30, row.y + 5);
    const UI::Point header = rig.At(30, 5);
    rig.driver.Move(header.x, header.y);
    rig.driver.Settle();
    CHECK(rig.Pixel(row.x + row.width - 2, row.y + 2) == Rgb(rig.theme.surface));
    rig.driver.Move(row.x + 30, row.y + 5);
    rig.driver.Leave();
    rig.driver.Settle();
    CHECK(rig.Pixel(row.x + row.width - 2, row.y + 2) == Rgb(rig.theme.surface));
}

TEST_CASE("ui table of 10000 rows has no widget per row and paints the rows that show", "[ui]")
{
    Rig rig(UI::ThemeId::Dusk, {320, 240}, 6);
    rig.table->AddColumn("Name");
    rig.table->AddColumn("N", UI::TableView::ColumnKind::Number);
    for (int index = 0; index < 10000; ++index)
    {
        char digits[8];
        std::snprintf(digits, sizeof digits, "%05d", index);
        rig.table->AddRow({"same", digits});
    }
    rig.driver.Settle();
    UI::ScrollView& scroll = rig.table->Scroller();
    CHECK(scroll.ContentSize().height == 10000 * RowHeight);
    CHECK(scroll.Content()->ChildCount() == 0);
    CHECK(rig.table->ChildCount() == 1);
    // Scrolled to row 4000 it paints the rows of the viewport, and they equal those of a table of
    // just those rows.
    const uint64_t painted = rig.table->PaintedRows();
    CHECK(painted <= 8);
    scroll.ScrollTo(0, 4000 * RowHeight);
    rig.driver.Settle();
    CHECK(rig.table->PaintedRows() - painted <= 8);
    Rig small(UI::ThemeId::Dusk, {320, 240}, 6);
    small.table->AddColumn("Name");
    small.table->AddColumn("N", UI::TableView::ColumnKind::Number);
    for (int index = 4000; index < 4012; ++index)
    {
        char digits[8];
        std::snprintf(digits, sizeof digits, "%05d", index);
        small.table->AddRow({"same", digits});
    }
    small.driver.Settle();
    const UI::Size viewport = scroll.ViewportSize();
    REQUIRE(viewport == small.table->Scroller().ViewportSize());
    for (int32_t y = 0; y < viewport.height; ++y)
    {
        for (int32_t x = 0; x < viewport.width; ++x)
        {
            REQUIRE(rig.Pixel(Origin + x, Origin + HeaderHeight + y) ==
                    small.Pixel(Origin + x, Origin + HeaderHeight + y));
        }
    }
    // The selection of the last row scrolls to it.
    rig.table->SetSelected(9999);
    rig.driver.Settle();
    CHECK(scroll.OffsetY() == scroll.ContentSize().height - viewport.height);
    // Sorting 10000 rows by a column, back to front, and by the first.
    rig.table->SortBy(1, false);
    CHECK(rig.table->RowAtPosition(0) == 9999);
    rig.table->SortBy(0, true);
    CHECK(rig.table->RowAtPosition(0) == 0);
    CHECK(rig.table->RowAtPosition(9999) == 9999);
}

TEST_CASE("ui table empty: a header and nothing else", "[ui]")
{
    Rig rig;
    rig.table->AddColumn("Name");
    rig.table->AddColumn("PID", UI::TableView::ColumnKind::Number);
    rig.driver.Settle();
    CHECK_FALSE(rig.table->Focusable());
    CHECK(rig.table->RowCount() == 0);
    CHECK(rig.table->Selected() == None);
    const UI::Point row = rig.At(30, HeaderHeight + 10);
    CHECK(rig.Pixel(row.x, row.y) == Rgb(rig.theme.surface));
    rig.driver.Click(row.x, row.y);
    CHECK(rig.window.Focus() == nullptr);
    // A title still sorts (nothing to move), and keys are not taken.
    rig.ClickHeader(0);
    CHECK(rig.table->SortColumn() == 0);
    CHECK_FALSE(rig.table->OnKey({KeyDown, UI::KeyAction::Press, 0}));
    // No columns at all: nothing to draw, nothing to break.
    Rig bare;
    bare.table->AddRow({"x"});
    bare.driver.Settle();
    CHECK(bare.table->ColumnWidths().empty());
    bare.driver.Click(60, 60);
    bare.driver.Click(60, 36);
    bare.ExpectCleanPaint();
}

TEST_CASE("ui table: rows changed while one is selected", "[ui]")
{
    Rig rig;
    rig.Fill();
    int calls = 0;
    rig.table->SetOnChanged([&](size_t) { ++calls; });
    rig.table->SortBy(0, true);
    // Order by name: cron httpd init Notes shell zsh. Select "init" (row 0).
    rig.table->SetSelected(0);
    // An edit that moves it keeps it selected.
    rig.table->SetCell(0, 0, "zzz");
    CHECK(rig.table->Selected() == 0);
    CHECK(rig.table->PositionOf(0) == 5);
    rig.table->SetCell(0, 0, "init");
    CHECK(rig.table->PositionOf(0) == 2);
    // A row added in the middle of the order is shown there; the selection stays on its row.
    CHECK(rig.table->AddRow({"idle", "2", "0.0", "1 MB"}) == 6);
    CHECK(rig.table->PositionOf(6) == 2);
    CHECK(rig.table->Selected() == 0);
    CHECK(rig.table->PositionOf(0) == 3);
    // Removing an earlier row renumbers the selection; removing the selected one moves it to the
    // row that takes its place in the shown order.
    rig.table->RemoveRow(1);
    CHECK(rig.table->Selected() == 0);
    rig.table->RemoveRow(0);
    CHECK(rig.table->Selected() != None);
    CHECK(rig.table->PositionOf(rig.table->Selected()) == 3);
    CHECK(rig.table->Cell(rig.table->Selected(), 0) == "Notes");
    // The last shown row removed: the new last.
    rig.table->SetSelected(rig.table->RowAtPosition(rig.table->RowCount() - 1));
    rig.table->RemoveRow(rig.table->Selected());
    CHECK(rig.table->PositionOf(rig.table->Selected()) == rig.table->RowCount() - 1);
    while (rig.table->RowCount() > 0)
    {
        rig.table->RemoveRow(0);
    }
    CHECK(rig.table->Selected() == None);
    CHECK(calls == 0);
    rig.driver.Settle();
    rig.Fill();
    rig.table->SetSelected(2);
    rig.table->Clear();
    CHECK(rig.table->Selected() == None);
    CHECK(rig.table->RowCount() == 0);
    rig.ExpectCleanPaint();
}

TEST_CASE("ui table disabled is faded, takes no click, key or focus", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.table->SetSelected(1);
    rig.driver.Settle();
    const std::vector<uint32_t> enabled = rig.driver.Pixels();
    rig.table->SetEnabled(false);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() != enabled);
    CHECK_FALSE(rig.window.SetFocus(rig.table, UI::FocusSource::Keyboard));
    rig.ClickRow(3);
    rig.ClickHeader(0);
    CHECK(rig.table->Selected() == 1);
    CHECK(rig.table->SortColumn() == None);
    rig.ExpectCleanPaint();
    rig.table->SetEnabled(true);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() == enabled);
}

TEST_CASE("ui table: a callback may remove the table", "[ui]")
{
    for (int which = 0; which < 3; ++which)
    {
        Rig rig;
        rig.Fill();
        const auto remove = [&] { rig.box->Remove(*rig.table); };
        rig.table->SetOnChanged([&](size_t) { remove(); });
        rig.table->SetOnActivated([&](size_t) { remove(); });
        rig.table->SetOnSorted([&](size_t, bool) { remove(); });
        if (which == 0)
        {
            rig.ClickRow(1);
        }
        else if (which == 1)
        {
            rig.table->SetOnChanged(nullptr);
            rig.ClickRow(1);
            rig.driver.Click(rig.RowRect(1).x + 20, rig.RowRect(1).y + 10);
        }
        else
        {
            rig.ClickHeader(2);
        }
        rig.driver.Settle();
        CHECK(rig.box->ChildCount() == 0);
        rig.driver.Tap(KeyDown);
        rig.driver.Click(40, 40);
    }
}

TEST_CASE("ui table painted by damage equals a repaint, over random changes", "[ui]")
{
    std::mt19937 random(9);
    Rig rig(UI::ThemeId::Dusk, {320, 240}, 5);
    rig.Fill();
    for (int index = 0; index < 20; ++index)
    {
        rig.table->AddRow({"p" + std::to_string(index), std::to_string(random() % 200),
                           std::to_string(random() % 10) + ".5",
                           std::to_string(random() % 50) + " MB"});
    }
    rig.driver.Settle();
    for (int round = 0; round < 250; ++round)
    {
        switch (random() % 11)
        {
        case 0:
            rig.ClickRow(random() % 5);
            break;
        case 1:
            rig.ClickHeader(random() % 4);
            break;
        case 2:
            rig.driver.Tap(random() % 2 == 0 ? KeyDown : KeyUp);
            break;
        case 3:
            rig.driver.Tap(random() % 2 == 0 ? KeyPageDown : KeyHome);
            break;
        case 4:
            rig.table->Scroller().ScrollTo(0, static_cast<int32_t>(random() % 400));
            break;
        case 5:
            rig.driver.Move(Origin + static_cast<int32_t>(random() % 290),
                            Origin + static_cast<int32_t>(random() % 170));
            break;
        case 6:
            rig.table->AddRow({"n" + std::to_string(round), std::to_string(random() % 100), "1.0",
                               "5 MB"});
            break;
        case 7:
            if (rig.table->RowCount() > 6)
            {
                rig.table->RemoveRow(random() % rig.table->RowCount());
            }
            break;
        case 8:
            rig.table->SetCell(random() % rig.table->RowCount(), random() % 4,
                               std::to_string(random() % 1000));
            break;
        case 9:
            rig.table->SetEnabled(random() % 3 != 0);
            break;
        default:
            rig.table->SetSelected(random() % rig.table->RowCount());
            break;
        }
        rig.ExpectCleanPaint();
    }
}

namespace
{

constexpr int32_t CellHeight = 79;

// A window with one icon grid at (20, 20), alone or in a scroll view that fills the width.
class GridRig
{
public:
    explicit GridRig(int32_t window_width = 290, int32_t window_height = 300,
                     int32_t scroll_height = 0, UI::ThemeId id = UI::ThemeId::Dusk)
        : host({window_width, window_height}), window(host), driver(host, window),
          theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        box = column.get();
        auto made = std::make_unique<UI::IconGrid>();
        grid = made.get();
        if (scroll_height != 0)
        {
            auto scroll = std::make_unique<UI::ScrollView>();
            scroll->SetScrollAxes(false, true);
            scroll->SetPreferredSize({0, scroll_height});
            scroll->SetContent(std::move(made));
            view = scroll.get();
            column->Add(std::move(scroll));
        }
        else
        {
            column->Add(std::move(made));
        }
        window.GetRoot().SetContent(std::move(column));
    }

    void Fill(size_t count = 7)
    {
        static const char* const names[] = {"home",  "system", "notes.txt", "tmp",
                                            "bin",   "etc",    "readme"};
        for (size_t index = 0; index < count; ++index)
        {
            const bool file = index % 3 == 2;
            grid->AddItem(count <= 7 ? names[index] : "item " + std::to_string(index),
                          file ? UI::GlyphId::File : UI::GlyphId::Folder,
                          file ? UI::IconGrid::Tone::Muted : UI::IconGrid::Tone::Accent);
        }
        driver.Settle();
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    UI::Point At(int32_t x, int32_t y) const
    {
        int32_t left = x;
        int32_t top = y;
        for (const UI::Widget* widget = grid; widget != nullptr; widget = widget->Parent())
        {
            left += widget->Bounds().x;
            top += widget->Bounds().y;
        }
        return {left, top};
    }

    // The cell's rectangle in the window.
    Rectangle Cell(size_t index) const
    {
        const Rectangle cell = grid->CellRectangle(index);
        const UI::Point at = At(cell.x, cell.y);
        return {at.x, at.y, cell.width, cell.height};
    }

    void ClickCell(size_t index)
    {
        const Rectangle cell = Cell(index);
        driver.Advance(500);
        driver.Click(cell.x + cell.width / 2, cell.y + 20);
        driver.Settle();
    }

    void ExpectCleanPaint()
    {
        driver.Settle();
        const std::vector<uint32_t> incremental = driver.Pixels();
        window.GetRoot().InvalidateAll();
        driver.Settle();
        REQUIRE(driver.Pixels() == incremental);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
    UI::IconGrid* grid = nullptr;
    UI::ScrollView* view = nullptr;
};

} // namespace

TEST_CASE("ui icon grid columns: at least 76 wide, 3 apart, the odd pixels to the first", "[ui]")
{
    for (int32_t width = 132; width <= 840; width += 37)
    {
        GridRig rig(width, 700);
        rig.Fill(23);
        const int32_t inner = width - 40 - 16;
        const int32_t columns = std::max(1, (inner + 3) / 79);
        REQUIRE(rig.grid->Columns() == columns);
        // The first row's cells fill the inner width with 3 px gaps.
        int32_t sum = 0;
        int32_t last_width = INT32_MAX;
        for (int32_t column = 0; column < columns; ++column)
        {
            const Rectangle cell = rig.grid->CellRectangle(static_cast<size_t>(column));
            CHECK(cell.width >= 76);
            CHECK(cell.width <= last_width);
            CHECK((column == 0 || last_width - cell.width <= 1));
            CHECK(cell.height == CellHeight);
            CHECK(cell.y == 8);
            if (column > 0)
            {
                const Rectangle before = rig.grid->CellRectangle(static_cast<size_t>(column - 1));
                CHECK(cell.x == before.x + before.width + 3);
            }
            else
            {
                CHECK(cell.x == 8);
            }
            last_width = cell.width;
            sum += cell.width;
        }
        CHECK(sum + 3 * (columns - 1) == inner);
        // Rows are one cell and a gap apart; the height is the rows' and the padding.
        const int32_t rows = (23 + columns - 1) / columns;
        const Rectangle second_row = rig.grid->CellRectangle(static_cast<size_t>(columns));
        if (rows > 1)
        {
            CHECK(second_row.y == 8 + CellHeight + 3);
        }
        CHECK(rig.grid->Bounds().height == 16 + rows * CellHeight + (rows - 1) * 3);
    }
}

TEST_CASE("ui icon grid icon size: the cell grows with the icon, the minimum width follows",
          "[ui]")
{
    GridRig rig(600, 700);
    rig.Fill(10);
    const Rectangle base = rig.grid->CellRectangle(0);
    CHECK(rig.grid->IconSizeDesign() == UI::IconGrid::IconSize);
    rig.grid->SetIconSize(64);
    rig.driver.Settle();
    const Rectangle larger = rig.grid->CellRectangle(0);
    CHECK(rig.grid->IconSizeDesign() == 64);
    CHECK(larger.height == base.height + 32);
    CHECK(rig.grid->Columns() <= 600 / 88);
    CHECK(larger.width >= 64 + 2 * UI::IconGrid::IconPadding);
    CHECK(rig.grid->CellAt({larger.x + 2, larger.y + larger.height - 2}) == 0);
    rig.grid->SetIconSize(5);
    CHECK(rig.grid->IconSizeDesign() == 16);
    rig.grid->SetIconSize(100000);
    CHECK(rig.grid->IconSizeDesign() == UI::IconGrid::MaximumIconSize);
}

TEST_CASE("ui icon grid hit testing: cells only, not the gaps, the border or past the last cell",
          "[ui]")
{
    GridRig rig(290, 400);
    rig.Fill(7);
    REQUIRE(rig.grid->Columns() == 3);
    for (size_t index = 0; index < 7; ++index)
    {
        const Rectangle cell = rig.grid->CellRectangle(index);
        CHECK(rig.grid->CellAt({cell.x + cell.width / 2, cell.y + cell.height / 2}) == index);
        CHECK(rig.grid->CellAt({cell.x, cell.y}) == index);
        CHECK(rig.grid->CellAt({cell.x + cell.width - 1, cell.y + cell.height - 1}) == index);
        // The gap to the right, the gap below, the padding.
        CHECK(rig.grid->CellAt({cell.x + cell.width, cell.y + 10}) == UI::IconGrid::None);
        CHECK(rig.grid->CellAt({cell.x + cell.width + 2, cell.y + 10}) == UI::IconGrid::None);
        CHECK(rig.grid->CellAt({cell.x + 10, cell.y + cell.height}) == UI::IconGrid::None);
        CHECK(rig.grid->CellAt({cell.x + 10, cell.y + cell.height + 2}) == UI::IconGrid::None);
    }
    CHECK(rig.grid->CellAt({3, 3}) == UI::IconGrid::None);
    CHECK(rig.grid->CellAt({-5, 20}) == UI::IconGrid::None);
    // The empty places of the last row, and below the grid.
    const Rectangle empty = rig.grid->CellRectangle(0);
    CHECK(rig.grid->CellAt({empty.x + 90, empty.y + 2 * (CellHeight + 3) + 10}) == UI::IconGrid::None);
    CHECK(rig.grid->CellAt({empty.x + 10, rig.grid->Bounds().height + 20}) == UI::IconGrid::None);
    CHECK(rig.grid->CellRectangle(7).width == 0);
}

TEST_CASE("ui icon grid look: hover raised, selected accent_soft, radius 6, the glyph's tone",
          "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    const UI::Theme& theme = rig.theme;
    const Rectangle first = rig.Cell(0);
    const Rectangle second = rig.Cell(1);
    // Nothing is painted behind a plain cell.
    CHECK(rig.Pixel(first.x + 1, first.y + 30) == Rgb(theme.surface));
    rig.grid->SetSelected(0);
    rig.driver.Enter(second.x + 5, second.y + 40);
    rig.driver.Move(second.x + 5, second.y + 40);
    rig.driver.Settle();
    CHECK(rig.Pixel(first.x + 1, first.y + 40) == Rgb(theme.accent_soft));
    CHECK(rig.Pixel(second.x + 1, second.y + 40) == Rgb(theme.raised));
    // Rounded: the very corner is not filled.
    CHECK(rig.Pixel(first.x, first.y) == Rgb(theme.surface));
    CHECK(rig.Pixel(second.x + second.width - 1, second.y + second.height - 1) == Rgb(theme.surface));
    // The selected one stays accent_soft under the pointer; leaving clears the hover.
    rig.driver.Move(first.x + 5, first.y + 40);
    rig.driver.Settle();
    CHECK(rig.Pixel(first.x + 1, first.y + 40) == Rgb(theme.accent_soft));
    CHECK(rig.Pixel(second.x + 1, second.y + 40) == Rgb(theme.surface));
    rig.driver.Leave();
    rig.driver.Settle();
    CHECK(rig.Pixel(first.x + 1, first.y + 40) == Rgb(theme.accent_soft));
    // The glyphs: a folder in accent, a file in muted, in the 32 px square above the label.
    const auto has = [&](const Rectangle& cell, uint32_t color)
    {
        for (int32_t y = cell.y + 6; y < cell.y + 38; ++y)
        {
            for (int32_t x = cell.x + (cell.width - 32) / 2; x < cell.x + (cell.width + 32) / 2; ++x)
            {
                if (rig.Pixel(x, y) == color)
                {
                    return true;
                }
            }
        }
        return false;
    };
    CHECK(has(rig.Cell(1), Rgb(theme.accent)));
    CHECK_FALSE(has(rig.Cell(1), Rgb(theme.muted)));
    CHECK(has(rig.Cell(2), Rgb(theme.muted)));
    CHECK_FALSE(has(rig.Cell(2), Rgb(theme.accent)));
}

TEST_CASE("ui icon grid shows an app's tile in place of a glyph", "[ui]")
{
    GridRig rig;
    rig.grid->AddAppItem("Files", UI::AppId::Files);
    rig.grid->AddItem("plain", UI::GlyphId::Folder);
    rig.driver.Settle();
    const Rectangle cell = rig.Cell(0);
    bool tile = false;
    for (int32_t y = cell.y + 6; y < cell.y + 38; ++y)
    {
        for (int32_t x = cell.x + 20; x < cell.x + 56; ++x)
        {
            tile = tile || rig.Pixel(x, y) == Rgb(UI::AppTileColor(UI::AppId::Files));
        }
    }
    CHECK(tile);
}

TEST_CASE("ui icon grid labels: centred, broken at a space or anywhere, two lines at most", "[ui]")
{
    UITest::UseSystemFonts();
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    std::string first;
    std::string second;
    UI::IconGrid::SplitLabel("notes.txt", 72, &first, &second);
    CHECK(first == "notes.txt");
    CHECK(second.empty());
    // At a space: the longest prefix that fits, cut after its last space, spaces trimmed.
    UI::IconGrid::SplitLabel("one two three four five", 72, &first, &second);
    CHECK(first == "one two");
    CHECK(second == "three four five");
    // Anywhere, in a word with no space.
    UI::IconGrid::SplitLabel("abcdefghijklmnopqrstuvwxyz0123456789", 72, &first, &second);
    CHECK(body.MeasureText(first.c_str()) <= 72);
    CHECK(first + second == "abcdefghijklmnopqrstuvwxyz0123456789");
    CHECK(first.size() > 4);
    // A width too small for one character still takes one.
    UI::IconGrid::SplitLabel("abc", 2, &first, &second);
    CHECK(first == "a");
    CHECK(second == "bc");
    UI::IconGrid::SplitLabel("", 72, &first, &second);
    CHECK(first.empty());
    CHECK(second.empty());
    // Drawn: centred in the cell, the second line cut with an ellipsis.
    GridRig rig;
    rig.grid->AddItem("one", UI::GlyphId::Folder);
    rig.grid->AddItem("an enormously long file name that cannot fit.txt", UI::GlyphId::File);
    rig.driver.Settle();
    const Rectangle one = rig.Cell(0);
    const int32_t text_y = one.y + 6 + 32 + 3;
    const int32_t label_width = one.width - 4;
    CHECK(DrawnLike(rig, {one.x + 2, text_y, label_width, 32}, Rgb(rig.theme.surface),
                    [&](Graphics::Canvas& canvas)
                    {
                        canvas.DrawText(body, one.x + 2 + (label_width - body.MeasureText("one")) / 2,
                                        text_y, "one", rig.theme.text);
                    }));
    const Rectangle two = rig.Cell(1);
    const std::string name = rig.grid->ItemText(1);
    UI::IconGrid::SplitLabel(name, two.width - 4, &first, &second);
    REQUIRE_FALSE(second.empty());
    REQUIRE(body.MeasureText(second.c_str()) > two.width - 4);
    CHECK(DrawnLike(rig, {two.x + 2, text_y, two.width - 4, 32}, Rgb(rig.theme.surface),
                    [&](Graphics::Canvas& canvas)
                    {
                        canvas.DrawText(body,
                                        two.x + 2 + (two.width - 4 - body.MeasureText(first.c_str())) / 2,
                                        text_y, first.c_str(), rig.theme.text);
                        canvas.DrawTextEllipsis(body, {two.x + 2, text_y + 16, two.width - 4, 16},
                                                second.c_str(), rig.theme.text);
                    }));
}

TEST_CASE("ui icon grid: whole words widen the cells instead of breaking a word", "[ui]")
{
    GridRig rig(290, 300);
    rig.grid->AddItem("Notifications", UI::GlyphId::Folder);
    rig.grid->AddItem("a b", UI::GlyphId::Folder);
    rig.driver.Settle();
    const int32_t narrow = rig.grid->CellRectangle(0).width;
    std::string first;
    std::string second;
    UI::IconGrid::SplitLabel("Notifications", narrow - 4, &first, &second);
    REQUIRE_FALSE(second.empty());
    rig.grid->SetWholeWords(true);
    rig.driver.Settle();
    const int32_t wide = rig.grid->CellRectangle(0).width;
    CHECK(wide > narrow);
    UI::IconGrid::SplitLabel("Notifications", wide - 4, &first, &second);
    CHECK(second.empty());
    UI::IconGrid::SplitLabel("Notifications", rig.grid->CellRectangle(1).width - 4, &first,
                             &second);
    CHECK(second.empty());
}

TEST_CASE("ui icon grid keys: two dimensions, the edges and a shorter last row", "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    REQUIRE(rig.grid->Columns() == 3);
    std::vector<size_t> changes;
    rig.grid->SetOnChanged([&](size_t index) { changes.push_back(index); });
    REQUIRE(rig.window.SetFocus(rig.grid, UI::FocusSource::Keyboard));
    // From nothing: Down and Right pick the first, Up and Left the last.
    rig.driver.Tap(KeyDown);
    CHECK(rig.grid->Selected() == 0);
    rig.grid->SetSelected(UI::IconGrid::None);
    rig.driver.Tap(KeyUp);
    CHECK(rig.grid->Selected() == 6);
    rig.grid->SetSelected(UI::IconGrid::None);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.grid->Selected() == 6);
    rig.grid->SetSelected(UI::IconGrid::None);
    rig.driver.Tap(KeyRight);
    CHECK(rig.grid->Selected() == 0);
    // Right goes on to the next row at a row's end, Left back.
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyRight);
    CHECK(rig.grid->Selected() == 3);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.grid->Selected() == 2);
    // Down is a row; the shorter last row has only its first cell, so Down from the second column
    // of the row above lands on the last cell, and from the last row does nothing.
    rig.driver.Tap(KeyDown);
    CHECK(rig.grid->Selected() == 5);
    rig.driver.Tap(KeyDown);
    CHECK(rig.grid->Selected() == 6);
    rig.driver.Tap(KeyDown);
    CHECK(rig.grid->Selected() == 6);
    rig.driver.Tap(KeyUp);
    CHECK(rig.grid->Selected() == 3);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyUp);
    CHECK(rig.grid->Selected() == 0);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.grid->Selected() == 0);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.grid->Selected() == 6);
    rig.driver.Tap(KeyRight);
    CHECK(rig.grid->Selected() == 6);
    rig.driver.Tap(KeyHome);
    CHECK(rig.grid->Selected() == 0);
    // Keys with Control, letters: not taken.
    rig.driver.Tap(KeyDown, Control);
    CHECK(rig.grid->Selected() == 0);
    CHECK_FALSE(rig.grid->OnText(U'h'));
    CHECK(changes.back() == 0);
    // The ring is round the whole grid, shown by keys.
    CHECK(rig.window.FocusRingShown());
    rig.driver.Settle();
    const UI::Point ring = rig.At(rig.grid->Bounds().width / 2, -2);
    CHECK(rig.Pixel(ring.x, ring.y) == Rgb(rig.theme.focus));
}

TEST_CASE("ui icon grid: a click selects, a double click or Enter activates, a gap only focuses",
          "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    std::vector<size_t> changes;
    std::vector<size_t> activated;
    rig.grid->SetOnChanged([&](size_t index) { changes.push_back(index); });
    rig.grid->SetOnActivated([&](size_t index) { activated.push_back(index); });
    rig.ClickCell(4);
    CHECK(rig.grid->Selected() == 4);
    CHECK(changes == std::vector<size_t>{4});
    CHECK(rig.window.Focus() == rig.grid);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.ClickCell(4);
    CHECK(changes.size() == 1);
    CHECK(activated.empty());
    rig.driver.Click(rig.Cell(4).x + rig.Cell(4).width / 2, rig.Cell(4).y + 20);
    CHECK(activated == std::vector<size_t>{4});
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated == std::vector<size_t>{4, 4});
    // A press in the gap between two cells keeps the selection.
    const Rectangle cell = rig.Cell(1);
    rig.driver.Advance(500);
    rig.driver.Click(cell.x + cell.width + 1, cell.y + 20);
    CHECK(rig.grid->Selected() == 4);
    // The program's SetSelected calls nothing and out of range clears.
    rig.grid->SetSelected(2);
    CHECK(changes == std::vector<size_t>{4});
    rig.grid->SetSelected(70);
    CHECK(rig.grid->Selected() == UI::IconGrid::None);
}

TEST_CASE("ui icon grid reflows on a resize and keeps its selection in view", "[ui]")
{
    GridRig rig(330, 220, 150);
    rig.Fill(40);
    REQUIRE(rig.window.SetFocus(rig.grid, UI::FocusSource::Keyboard));
    rig.grid->SetSelected(22);
    rig.driver.Settle();
    const UI::Size viewport = rig.view->ViewportSize();
    for (const int32_t width : {330, 190, 520, 250, 700, 140})
    {
        rig.host.Resize({width, 220});
        rig.window.Resized();
        rig.driver.Settle();
        CHECK(rig.grid->Selected() == 22);
        CHECK(rig.grid->Columns() == std::max(1, (rig.grid->Bounds().width - 16 + 3) / 79));
        const Rectangle cell = rig.grid->CellRectangle(22);
        const int32_t top = cell.y - rig.view->OffsetY();
        CHECK(top >= 0);
        CHECK(top + cell.height <= rig.view->ViewportSize().height);
        rig.ExpectCleanPaint();
    }
    (void)viewport;
}

TEST_CASE("ui icon grid of 10000 cells has no widget per cell and paints the cells that show",
          "[ui]")
{
    GridRig rig(330, 220, 150);
    for (int index = 0; index < 10000; ++index)
    {
        rig.grid->AddItem("n" + std::to_string(index), UI::GlyphId::File, UI::IconGrid::Tone::Muted);
    }
    rig.driver.Settle();
    CHECK(rig.grid->ChildCount() == 0);
    const size_t columns = static_cast<size_t>(rig.grid->Columns());
    CHECK(rig.grid->PaintedCells() <= 3 * columns);
    const uint64_t painted = rig.grid->PaintedCells();
    rig.view->ScrollTo(0, 800000);
    rig.driver.Settle();
    CHECK(rig.grid->PaintedCells() - painted <= 3 * columns);
    rig.grid->SetSelected(9999);
    rig.driver.Settle();
    const Rectangle cell = rig.grid->CellRectangle(9999);
    CHECK(cell.y - rig.view->OffsetY() >= 0);
    CHECK(cell.y + cell.height - rig.view->OffsetY() <= rig.view->ViewportSize().height);
}

TEST_CASE("ui icon grid empty, removal, disabled and callbacks that remove it", "[ui]")
{
    GridRig rig;
    rig.driver.Settle();
    CHECK_FALSE(rig.grid->Focusable());
    CHECK(rig.grid->Bounds().height == 16);
    CHECK_FALSE(rig.grid->OnKey({KeyDown, UI::KeyAction::Press, 0}));
    rig.Fill(7);
    CHECK(rig.grid->Focusable());
    rig.grid->SetSelected(3);
    rig.grid->RemoveItem(1);
    CHECK(rig.grid->Selected() == 2);
    rig.grid->RemoveItem(2);
    CHECK(rig.grid->Selected() == 2);
    CHECK(rig.grid->ItemText(2) == "bin");
    rig.grid->SetSelected(rig.grid->ItemCount() - 1);
    rig.grid->RemoveItem(rig.grid->ItemCount() - 1);
    CHECK(rig.grid->Selected() == rig.grid->ItemCount() - 1);
    while (rig.grid->ItemCount() > 0)
    {
        rig.grid->RemoveItem(0);
    }
    CHECK(rig.grid->Selected() == UI::IconGrid::None);
    CHECK_FALSE(rig.grid->Focusable());
    rig.ExpectCleanPaint();
    // Disabled: faded, no focus, click or key.
    rig.Fill(7);
    rig.grid->SetSelected(1);
    rig.driver.Settle();
    const std::vector<uint32_t> enabled = rig.driver.Pixels();
    rig.grid->SetEnabled(false);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() != enabled);
    CHECK_FALSE(rig.window.SetFocus(rig.grid, UI::FocusSource::Keyboard));
    rig.ClickCell(3);
    CHECK(rig.grid->Selected() == 1);
    rig.ExpectCleanPaint();
    rig.driver.Leave();
    rig.grid->SetEnabled(true);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() == enabled);
    // A callback that removes the grid.
    for (const bool activate : {false, true})
    {
        GridRig gone;
        gone.Fill(7);
        const auto remove = [&] { gone.box->Remove(*gone.grid); };
        gone.grid->SetOnChanged([&](size_t) { remove(); });
        gone.grid->SetOnActivated([&](size_t) { remove(); });
        if (activate)
        {
            gone.grid->SetOnChanged(nullptr);
            gone.ClickCell(2);
            gone.driver.Click(gone.Cell(2).x + gone.Cell(2).width / 2, gone.Cell(2).y + 20);
        }
        else
        {
            gone.ClickCell(2);
        }
        gone.driver.Settle();
        CHECK(gone.box->ChildCount() == 0);
        gone.driver.Tap(KeyDown);
        gone.driver.Click(60, 60);
    }
}

TEST_CASE("ui icon grid painted by damage equals a repaint, over random changes", "[ui]")
{
    std::mt19937 random(13);
    for (const int32_t scroll : {0, 150})
    {
        GridRig rig(290, 300, scroll);
        rig.Fill(15);
        for (int round = 0; round < 200; ++round)
        {
            switch (random() % 9)
            {
            case 0:
                rig.ClickCell(random() % rig.grid->ItemCount());
                break;
            case 1:
                rig.driver.Tap(static_cast<uint16_t>(random() % 2 == 0 ? KeyDown : KeyUp));
                break;
            case 2:
                rig.driver.Tap(static_cast<uint16_t>(random() % 2 == 0 ? KeyLeft : KeyRight));
                break;
            case 3:
                rig.driver.Move(Origin + static_cast<int32_t>(random() % 250),
                                Origin + static_cast<int32_t>(random() % 260));
                break;
            case 4:
                rig.grid->AddItem("added " + std::to_string(round), UI::GlyphId::Folder);
                break;
            case 5:
                if (rig.grid->ItemCount() > 5)
                {
                    rig.grid->RemoveItem(random() % rig.grid->ItemCount());
                }
                break;
            case 6:
                if (rig.view != nullptr)
                {
                    rig.view->ScrollTo(0, static_cast<int32_t>(random() % 300));
                }
                break;
            case 7:
                rig.grid->SetEnabled(random() % 3 != 0);
                break;
            default:
                rig.grid->SetSelected(random() % rig.grid->ItemCount());
                break;
            }
            rig.ExpectCleanPaint();
        }
    }
}

// Sheets: one picture per control and theme, pinned by checksum (render_support.h). The pins are
// in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta, ContrastDark,
// ContrastLight.
namespace
{

struct TableState
{
    size_t selected = None;
    bool focus = false;
    bool disabled = false;
    bool hover = false;
    size_t sort_column = None;
    bool ascending = true;
    int32_t scroll = 0;
};

UITest::SheetCell TableCell(const std::string& name, UI::Size size, std::vector<Row> rows,
                            const TableState& state, int32_t visible_rows = 6)
{
    return {name, size,
            [=](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto made = std::make_unique<UI::TableView>();
                UI::TableView* table = made.get();
                table->SetVisibleRows(visible_rows);
                table->AddColumn("Name");
                table->AddColumn("PID", UI::TableView::ColumnKind::Number);
                table->AddColumn("CPU", UI::TableView::ColumnKind::Number);
                table->AddColumn("Memory", UI::TableView::ColumnKind::Number);
                for (const Row& row : rows)
                {
                    table->AddRow(row);
                }
                column->Add(std::move(made));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                if (state.sort_column != None)
                {
                    table->SortBy(state.sort_column, state.ascending);
                }
                table->SetSelected(state.selected);
                table->Scroller().ScrollTo(0, state.scroll);
                driver.Settle();
                if (state.hover)
                {
                    const Rectangle row = table->RowRectangle(3);
                    const UI::Point at = {table->Bounds().x + 30, table->Bounds().y + row.y + 8};
                    driver.Enter(at.x, at.y);
                    driver.Move(at.x, at.y);
                }
                if (state.focus)
                {
                    driver.window.SetFocus(table, UI::FocusSource::Keyboard);
                }
                if (state.disabled)
                {
                    table->SetEnabled(false);
                }
            }};
}

std::vector<UITest::SheetCell> TableCells()
{
    TableState plain;
    TableState selected;
    selected.selected = 2;
    TableState sorted;
    sorted.sort_column = 0;
    sorted.selected = 0;
    TableState numbers;
    numbers.sort_column = 2;
    numbers.ascending = false;
    TableState hover;
    hover.hover = true;
    hover.selected = 1;
    TableState focus;
    focus.focus = true;
    focus.selected = 4;
    TableState disabled;
    disabled.disabled = true;
    disabled.selected = 1;
    TableState scrolled;
    scrolled.selected = 9;
    scrolled.scroll = 3 * RowHeight + 8;
    std::vector<Row> many;
    for (int index = 0; index < 14; ++index)
    {
        many.push_back({"task " + std::to_string(index), std::to_string(index * 7 + 1),
                        std::to_string(index % 5) + "." + std::to_string(index % 10), "1.5 MB"});
    }
    return {
        TableCell("rows as the prototype's task table", {320, 210}, Processes(), plain),
        TableCell("selected", {320, 210}, Processes(), selected),
        TableCell("sorted by name, arrow up", {320, 210}, Processes(), sorted),
        TableCell("sorted by CPU, descending", {320, 210}, Processes(), numbers),
        TableCell("hover over a row", {320, 210}, Processes(), hover),
        TableCell("focus ring", {320, 210}, Processes(), focus),
        TableCell("disabled", {320, 210}, Processes(), disabled),
        TableCell("empty", {320, 210}, {}, plain),
        TableCell("narrow, cells cut", {230, 210},
                  {{"a very long process name", "1", "0.0", "1 MB"}, {"b", "22", "10.5", "100 MB"}},
                  selected),
        TableCell("scrolled, its header stays", {320, 190}, many, scrolled, 5),
    };
}

constexpr uint32_t TablePins[UI::ThemeCount] = {0xd6758ea1, 0x3e060956, 0x7ec2f01d, 0x93c85756, 0xd72e4ba6, 0xc4f6330b, 0x71007a89, 0x0a76c213};

} // namespace

TEST_CASE("ui table sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("table", TablePins, TableCells(), 2);
}

namespace
{

struct GridState
{
    size_t selected = UI::IconGrid::None;
    bool focus = false;
    bool disabled = false;
    bool hover = false;
    int32_t scroll = -1;
};

struct GridItem
{
    std::string text;
    UI::GlyphId glyph;
    UI::IconGrid::Tone tone;
    int32_t app;
};

UITest::SheetCell GridCell(const std::string& name, UI::Size size, std::vector<GridItem> items,
                           const GridState& state)
{
    return {name, size,
            [=](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto made = std::make_unique<UI::IconGrid>();
                UI::IconGrid* grid = made.get();
                for (const GridItem& item : items)
                {
                    if (item.app >= 0)
                    {
                        grid->AddAppItem(item.text, static_cast<UI::AppId>(item.app));
                    }
                    else
                    {
                        grid->AddItem(item.text, item.glyph, item.tone);
                    }
                }
                UI::ScrollView* view = nullptr;
                if (state.scroll >= 0)
                {
                    auto scroll = std::make_unique<UI::ScrollView>();
                    scroll->SetScrollAxes(false, true);
                    scroll->SetPreferredSize({size.width - 2 * Origin, size.height - 2 * Origin});
                    scroll->SetContent(std::move(made));
                    view = scroll.get();
                    column->Add(std::move(scroll));
                }
                else
                {
                    column->Add(std::move(made));
                }
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                grid->SetSelected(state.selected);
                if (view != nullptr)
                {
                    view->ScrollTo(0, state.scroll);
                }
                driver.Settle();
                if (state.hover)
                {
                    const Rectangle cell = grid->CellRectangle(1);
                    int32_t left = cell.x + 5;
                    int32_t top = cell.y + 40;
                    for (const UI::Widget* widget = grid; widget != nullptr; widget = widget->Parent())
                    {
                        left += widget->Bounds().x;
                        top += widget->Bounds().y;
                    }
                    driver.Enter(left, top);
                    driver.Move(left, top);
                }
                if (state.focus)
                {
                    driver.window.SetFocus(grid, UI::FocusSource::Keyboard);
                }
                if (state.disabled)
                {
                    grid->SetEnabled(false);
                }
            }};
}

std::vector<UITest::SheetCell> GridCells()
{
    using Tone = UI::IconGrid::Tone;
    const auto folder = [](const char* name) { return GridItem{name, UI::GlyphId::Folder, Tone::Accent, -1}; };
    const auto file = [](const char* name) { return GridItem{name, UI::GlyphId::File, Tone::Muted, -1}; };
    const auto app = [](const char* name, UI::AppId id)
    { return GridItem{name, UI::GlyphId::Folder, Tone::Accent, static_cast<int32_t>(id)}; };
    const std::vector<GridItem> files = {folder("home"),    folder("system"), file("notes.txt"),
                                         folder("tmp"),     file("readme.md"), file("a long file name.txt"),
                                         folder("etc")};
    const std::vector<GridItem> tiles = {app("Files", UI::AppId::Files),
                                         app("Terminal", UI::AppId::Terminal),
                                         app("Notes", UI::AppId::Notes),
                                         app("Calculator", UI::AppId::Calculator),
                                         app("Settings", UI::AppId::Settings)};
    GridState selected;
    selected.selected = 1;
    GridState hover;
    hover.hover = true;
    hover.selected = 0;
    GridState focus;
    focus.focus = true;
    focus.selected = 4;
    GridState disabled;
    disabled.disabled = true;
    disabled.selected = 1;
    GridState scrolled;
    scrolled.scroll = 60;
    scrolled.selected = 11;
    std::vector<GridItem> many;
    for (int index = 0; index < 18; ++index)
    {
        many.push_back(index % 3 == 0 ? file(("file " + std::to_string(index)).c_str())
                                      : folder(("folder " + std::to_string(index)).c_str()));
    }
    return {
        GridCell("the prototype's file grid", {290, 290}, files, {}),
        GridCell("selected", {290, 290}, files, selected),
        GridCell("hover and selected", {290, 290}, files, hover),
        GridCell("focus ring", {290, 290}, files, focus),
        GridCell("disabled", {290, 290}, files, disabled),
        GridCell("app tiles", {290, 190}, tiles, selected),
        GridCell("one column", {150, 290}, files, selected),
        GridCell("empty", {290, 80}, {}, {}),
        GridCell("in a scroll view, scrolled", {290, 190}, many, scrolled),
    };
}

constexpr uint32_t GridPins[UI::ThemeCount] = {0x246b545c, 0xc8cd5843, 0x9160c7c2, 0xb02140f8, 0x137d8ad6, 0xd6685027, 0x4f7df32f, 0xcef65f4d};

} // namespace

TEST_CASE("ui icon grid sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("icon-grid", GridPins, GridCells(), 2);
}

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyA = 30;
constexpr uint8_t Shift = UI::Mask(UI::Modifier::Shift);
constexpr uint8_t Super = UI::Mask(UI::Modifier::Super);

void ClickCellWith(GridRig& rig, size_t index, uint8_t modifiers)
{
    const Rectangle cell = rig.Cell(index);
    rig.driver.Advance(500);
    rig.driver.Click(cell.x + cell.width / 2, cell.y + 20, modifiers);
    rig.driver.Settle();
}

bool Overlap(const Rectangle& a, const Rectangle& b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
           b.y < a.y + a.height;
}

} // namespace

TEST_CASE("ui icon grid: without multiple selection a modifier click still selects one", "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    rig.ClickCell(1);
    ClickCellWith(rig, 3, Super);
    ClickCellWith(rig, 5, Shift);
    CHECK(rig.grid->Selected() == 5);
    CHECK(rig.grid->SelectedCount() == 1);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{5});
    rig.driver.Tap(KeyA, Super);
    CHECK(rig.grid->SelectedCount() == 1);
}

TEST_CASE("ui icon grid: Super toggles, Shift selects a range, Super+A all, Escape clears",
          "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    rig.grid->SetMultipleSelection(true);
    std::vector<size_t> changes;
    std::vector<size_t> activated;
    rig.grid->SetOnChanged([&](size_t index) { changes.push_back(index); });
    rig.grid->SetOnActivated([&](size_t index) { activated.push_back(index); });
    rig.ClickCell(1);
    ClickCellWith(rig, 4, Shift);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{1, 2, 3, 4});
    CHECK(rig.grid->Selected() == 4);
    ClickCellWith(rig, 2, Super);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{1, 3, 4});
    CHECK(rig.grid->IsSelected(3));
    CHECK_FALSE(rig.grid->IsSelected(2));
    ClickCellWith(rig, 6, Control);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{1, 3, 4, 6});
    CHECK(rig.grid->Selected() == 6);
    CHECK(changes.size() == 4);

    // A plain click on one of several keeps them until the release, so they can be dragged.
    const Rectangle three = rig.Cell(3);
    rig.driver.Advance(500);
    rig.driver.Press(three.x + three.width / 2, three.y + 20);
    CHECK(rig.grid->SelectedCount() == 4);
    rig.driver.Release(three.x + three.width / 2, three.y + 20);
    rig.driver.Settle();
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{3});
    CHECK(rig.grid->Selected() == 3);

    rig.driver.Tap(KeyRight, Shift);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{3, 4});
    rig.driver.Tap(KeyA, Super);
    CHECK(rig.grid->SelectedCount() == 7);
    rig.driver.Tap(KeyEscape);
    CHECK(rig.grid->SelectedCount() == 0);
    CHECK(rig.grid->Selected() == UI::IconGrid::None);
    CHECK(changes.back() == UI::IconGrid::None);
    CHECK(activated.empty());

    // The program sets several without a callback.
    const size_t before = changes.size();
    rig.grid->SetSelectedItems({0, 5}, 5);
    CHECK(rig.grid->SelectedItems() == std::vector<size_t>{0, 5});
    CHECK(rig.grid->Selected() == 5);
    CHECK(changes.size() == before);
}

TEST_CASE("ui icon grid: a drag from empty space selects the cells under the band", "[ui]")
{
    GridRig rig;
    rig.Fill(7);
    rig.grid->SetMultipleSelection(true);
    rig.ClickCell(0);
    const Rectangle first = rig.Cell(0);
    const Rectangle last = rig.Cell(4);
    const UI::Point from{first.x + first.width + 1, first.y + 4};
    const UI::Point to{last.x + last.width / 2, last.y + last.height / 2};
    rig.driver.Advance(500);
    rig.driver.Press(from.x, from.y);
    CHECK(rig.grid->SelectedCount() == 0);
    rig.driver.Move((from.x + to.x) / 2, (from.y + to.y) / 2);
    rig.driver.Move(to.x, to.y);
    const Rectangle band{std::min(from.x, to.x), std::min(from.y, to.y),
                         std::abs(to.x - from.x), std::abs(to.y - from.y)};
    std::vector<size_t> expected;
    for (size_t index = 0; index < 7; ++index)
    {
        if (Overlap(band, rig.Cell(index)))
        {
            expected.push_back(index);
        }
    }
    REQUIRE(expected.size() >= 2);
    CHECK(rig.grid->SelectedItems() == expected);
    CHECK(rig.grid->Band().width > 0);
    rig.driver.Release(to.x, to.y);
    rig.driver.Settle();
    CHECK(rig.grid->SelectedItems() == expected);
    CHECK(rig.grid->Band().width == 0);

    // Super keeps what was selected and toggles what the band covers.
    rig.grid->SetSelectedItems({6}, 6);
    rig.driver.Advance(500);
    rig.driver.Press(from.x, from.y, Super);
    rig.driver.Move(to.x, to.y, Super);
    rig.driver.Release(to.x, to.y);
    expected.push_back(6);
    std::sort(expected.begin(), expected.end());
    CHECK(rig.grid->SelectedItems() == expected);
}

TEST_CASE("ui table: Super toggles rows, Shift selects a range, a band below the rows", "[ui]")
{
    Rig rig(UI::ThemeId::Dusk, {320, 320}, 9);
    rig.Fill();
    rig.table->SetMultipleSelection(true);
    std::vector<size_t> changes;
    rig.table->SetOnChanged([&](size_t row) { changes.push_back(row); });
    rig.ClickRow(1);
    rig.ClickRow(3, 20, Shift);
    CHECK(rig.table->SelectedRows() == std::vector<size_t>{1, 2, 3});
    rig.ClickRow(2, 20, Super);
    rig.ClickRow(5, 20, Control);
    CHECK(rig.table->SelectedRows() == std::vector<size_t>{1, 3, 5});
    CHECK(rig.table->Selected() == 5);
    CHECK(rig.table->SelectedCount() == 3);
    rig.driver.Tap(KeyUp, Shift);
    CHECK(rig.table->SelectedRows() == std::vector<size_t>{4, 5});
    rig.driver.Tap(KeyA, Super);
    CHECK(rig.table->SelectedCount() == 6);
    rig.driver.Tap(KeyEscape);
    CHECK(rig.table->SelectedCount() == 0);
    CHECK(changes.back() == None);

    // The shown order counts: after a sort by PID a range follows the rows on screen.
    rig.ClickHeader(1);
    rig.ClickRow(0);
    rig.ClickRow(2, 20, Shift);
    std::vector<size_t> shown;
    for (size_t position = 0; position < 3; ++position)
    {
        shown.push_back(rig.table->RowAtPosition(position));
    }
    std::sort(shown.begin(), shown.end());
    CHECK(rig.table->SelectedRows() == shown);

    const Rectangle bottom = rig.RowRect(5);
    const Rectangle middle = rig.RowRect(3);
    const int32_t below = bottom.y + bottom.height + 10;
    rig.driver.Advance(500);
    rig.driver.Press(bottom.x + 40, below);
    CHECK(rig.table->SelectedCount() == 0);
    rig.driver.Move(bottom.x + 60, middle.y + middle.height / 2);
    rig.driver.Release(bottom.x + 60, middle.y + middle.height / 2);
    shown.clear();
    for (size_t position = 3; position < 6; ++position)
    {
        shown.push_back(rig.table->RowAtPosition(position));
    }
    std::sort(shown.begin(), shown.end());
    CHECK(rig.table->SelectedRows() == shown);
}

TEST_CASE("ui table: without multiple selection a Shift click selects one row", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.ClickRow(1);
    rig.ClickRow(3, 20, Shift);
    CHECK(rig.table->SelectedRows() == std::vector<size_t>{3});
    CHECK(rig.table->SelectedCount() == 1);
}
