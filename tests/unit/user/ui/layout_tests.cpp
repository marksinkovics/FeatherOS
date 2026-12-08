#include <catch2/catch_test_macros.hpp>

#include "user/ui/layout.h"
#include "user/ui/root.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

namespace
{

// A widget of a fixed size. With `wrap` its height follows its width like wrapped text of
// `size.width * size.height` pixels of area.
class Leaf : public UI::Widget
{
public:
    explicit Leaf(UI::Size size, bool wrap = false, int* counter = nullptr)
        : m_size(size), m_wrap(wrap), m_counter(counter)
    {
    }

    UI::Size Measure(int32_t available_width) override
    {
        if (m_counter != nullptr)
        {
            ++*m_counter;
        }
        if (!m_wrap || available_width < 0)
        {
            return m_size;
        }
        const int64_t width = std::max(available_width, 1);
        const int64_t area = static_cast<int64_t>(m_size.width) * m_size.height;
        return {available_width, static_cast<int32_t>((area + width - 1) / width)};
    }

private:
    UI::Size m_size;
    bool m_wrap;
    int* m_counter;
};

// A leaf whose size is in design pixels.
class DesignLeaf : public UI::Widget
{
public:
    DesignLeaf(int32_t width, int32_t height) : m_width(width), m_height(height) {}

    UI::Size Measure(int32_t) override
    {
        return {Px(m_width), Px(m_height)};
    }

private:
    int32_t m_width;
    int32_t m_height;
};

UI::Widget& AddLeaf(UI::Widget& parent, int32_t width, int32_t height, UI::LayoutParams params = {})
{
    UI::Widget& leaf = parent.Add(std::make_unique<Leaf>(UI::Size{width, height}));
    leaf.SetLayout(params);
    return leaf;
}

struct Box4
{
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;

    bool operator==(const Box4&) const = default;
};

Box4 BoundsOf(const UI::Widget& widget)
{
    const Graphics::Rectangle bounds = widget.Bounds();
    return {bounds.x, bounds.y, bounds.width, bounds.height};
}

std::ostream& operator<<(std::ostream& out, const UI::Size& size)
{
    return out << '{' << size.width << ',' << size.height << '}';
}

std::ostream& operator<<(std::ostream& out, const Box4& box)
{
    return out << '{' << box.x << ',' << box.y << ',' << box.width << ',' << box.height << '}';
}

UI::LayoutParams Params(int32_t stretch, UI::Align align)
{
    UI::LayoutParams params;
    params.stretch = stretch;
    params.align = align;
    return params;
}

} // namespace

TEST_CASE("ui layout grid columns follow the prototype's auto-fit for every window width",
          "[ui]")
{
    constexpr int32_t Minimum = 230;
    constexpr int32_t ColumnGap = 18;
    constexpr int32_t RowGap = 14;
    constexpr int32_t Padding = 12;
    constexpr size_t Sections = 12;
    constexpr size_t SpanningSection = 9;

    const auto height_of = [](size_t index) { return static_cast<int32_t>(20 + 7 * index); };

    for (int32_t window = 250; window <= 1500; ++window)
    {
        INFO("window " << window);
        UI::Root root({window, 600});
        auto grid = std::make_unique<UI::GridLayout>();
        grid->SetMinimumColumnWidth(Minimum);
        grid->SetGaps(ColumnGap, RowGap);
        grid->SetPadding({Padding, Padding, Padding, Padding});
        UI::GridLayout& content = static_cast<UI::GridLayout&>(root.SetContent(std::move(grid)));
        std::vector<UI::Widget*> sections;
        for (size_t index = 0; index < Sections; ++index)
        {
            UI::LayoutParams params;
            params.span = index == SpanningSection;
            sections.push_back(&AddLeaf(content, 1, height_of(index), params));
        }
        root.Layout();

        // The browser's rule, searched the other way round: the most columns that still fit.
        const int32_t inner = window - 2 * Padding;
        int32_t columns = 1;
        while ((columns + 1) * Minimum + columns * ColumnGap <= inner)
        {
            ++columns;
        }
        REQUIRE(UI::GridLayout::ColumnCount(inner, Minimum, ColumnGap) == columns);
        const int32_t room = std::max(inner, columns == 1 ? Minimum : 0);
        const int32_t shared = room - (columns - 1) * ColumnGap;
        const auto column_width = [&](int32_t column)
        { return shared / columns + (column < shared % columns ? 1 : 0); };
        const auto column_x = [&](int32_t column)
        {
            int32_t x = Padding;
            for (int32_t before = 0; before < column; ++before)
            {
                x += column_width(before) + ColumnGap;
            }
            return x;
        };

        int32_t y = Padding;
        size_t index = 0;
        bool first_row = true;
        while (index < Sections)
        {
            if (!first_row)
            {
                y += RowGap;
            }
            first_row = false;
            if (index == SpanningSection)
            {
                CHECK(BoundsOf(*sections[index]) ==
                      Box4{Padding, y, shared + (columns - 1) * ColumnGap, height_of(index)});
                y += height_of(index);
                ++index;
                continue;
            }
            int32_t row_height = 0;
            for (int32_t column = 0; column < columns && index < Sections &&
                                     index != SpanningSection;
                 ++column, ++index)
            {
                CHECK(BoundsOf(*sections[index]) ==
                      Box4{column_x(column), y, column_width(column), height_of(index)});
                row_height = std::max(row_height, height_of(index));
            }
            y += row_height;
        }
        const UI::Size measured = content.Measure(window);
        CHECK(measured.height == y + Padding);
        CHECK(measured.width == shared + (columns - 1) * ColumnGap + 2 * Padding);
    }
}

TEST_CASE("ui layout grid column counts at the prototype's breakpoints", "[ui]")
{
    // minmax(230px, 1fr) with an 18 px gap: n columns need 248 n - 18 px.
    CHECK(UI::GridLayout::ColumnCount(226, 230, 18) == 1);
    CHECK(UI::GridLayout::ColumnCount(477, 230, 18) == 1);
    CHECK(UI::GridLayout::ColumnCount(478, 230, 18) == 2);
    CHECK(UI::GridLayout::ColumnCount(725, 230, 18) == 2);
    CHECK(UI::GridLayout::ColumnCount(726, 230, 18) == 3);
    CHECK(UI::GridLayout::ColumnCount(1476, 230, 18) == 6);
    CHECK(UI::GridLayout::ColumnCount(0, 230, 18) == 1);
    CHECK(UI::GridLayout::ColumnCount(-5, 230, 18) == 1);
    CHECK(UI::GridLayout::ColumnCount(1000, 0, -3) == 1000);
    CHECK(UI::GridLayout::ColumnCount(INT64_C(1) << 40, 1, 0) == INT32_MAX);
}

TEST_CASE("ui layout grid gives the remainder pixels to the first columns", "[ui]")
{
    UI::Root root({1000, 100});
    auto grid = std::make_unique<UI::GridLayout>();
    grid->SetMinimumColumnWidth(300);
    grid->SetGaps(18, 0);
    UI::Widget& content = root.SetContent(std::move(grid));
    UI::Widget* cells[3];
    for (UI::Widget*& cell : cells)
    {
        cell = &AddLeaf(content, 1, 10);
    }
    root.Layout();
    // 3 columns, 964 shared: 321 each and one pixel over.
    CHECK(BoundsOf(*cells[0]) == Box4{0, 0, 322, 10});
    CHECK(BoundsOf(*cells[1]) == Box4{340, 0, 321, 10});
    CHECK(BoundsOf(*cells[2]) == Box4{679, 0, 321, 10});
}

TEST_CASE("ui layout grid collapses columns no child fills, unless one spans", "[ui]")
{
    for (const bool spanning : {false, true})
    {
        UI::Root root({1500, 100});
        auto grid = std::make_unique<UI::GridLayout>();
        grid->SetMinimumColumnWidth(230);
        grid->SetGaps(18, 14);
        UI::Widget& content = root.SetContent(std::move(grid));
        UI::LayoutParams span;
        span.span = spanning;
        UI::Widget& first = AddLeaf(content, 1, 10, span);
        UI::Widget& second = AddLeaf(content, 1, 10);
        UI::Widget& third = AddLeaf(content, 1, 10);
        root.Layout();
        if (spanning)
        {
            CHECK(BoundsOf(first) == Box4{0, 0, 1500, 10});
            // With a spanning child no column collapses: six columns of (1500 - 90) / 6.
            CHECK(BoundsOf(second) == Box4{0, 24, 235, 10});
            CHECK(BoundsOf(third) == Box4{253, 24, 235, 10});
        }
        else
        {
            // Three columns of (1500 - 36) / 3 = 488.
            CHECK(BoundsOf(first) == Box4{0, 0, 488, 10});
            CHECK(BoundsOf(second) == Box4{506, 0, 488, 10});
            CHECK(BoundsOf(third) == Box4{1012, 0, 488, 10});
        }
    }
    UI::GridLayout empty;
    CHECK(empty.Measure(500) == UI::Size{500, 0});
}

TEST_CASE("ui layout grid rows take the height of the width they get", "[ui]")
{
    UI::Root root({700, 100});
    auto grid = std::make_unique<UI::GridLayout>();
    grid->SetMinimumColumnWidth(200);
    grid->SetGaps(10, 5);
    UI::Widget& content = root.SetContent(std::move(grid));
    UI::Widget* texts[4];
    for (UI::Widget*& text : texts)
    {
        text = &content.Add(std::make_unique<Leaf>(UI::Size{100, 100}, true));
    }
    root.Layout();
    // 700 px: 3 columns share 680, 226 each and two pixels over, for the first two.
    CHECK(BoundsOf(*texts[0]) == Box4{0, 0, 227, 45});
    CHECK(BoundsOf(*texts[1]) == Box4{237, 0, 227, 45});
    CHECK(BoundsOf(*texts[2]) == Box4{474, 0, 226, 45});
    // 4 children, 3 columns, so the fourth is on a second row 5 px below.
    CHECK(BoundsOf(*texts[3]).y == 50);
    CHECK(BoundsOf(*texts[3]).height == 45);
    CHECK(content.Measure(700).height == 95);
}

TEST_CASE("ui layout grid unbounded is one column of the minimum width", "[ui]")
{
    UI::GridLayout grid;
    grid.SetMinimumColumnWidth(230);
    grid.SetPadding({3, 4, 5, 6});
    AddLeaf(grid, 1, 10);
    AddLeaf(grid, 1, 12);
    CHECK(grid.Measure(UI::Unbounded) == UI::Size{230 + 8, 10 + 12 + 10});
    grid.SetGaps(0, 7);
    CHECK(grid.Measure(UI::Unbounded) == UI::Size{238, 10 + 12 + 7 + 10});
    // Narrower than a column, the column keeps its minimum and the grid reports it.
    CHECK(grid.Measure(100) == UI::Size{238, 39});
}

TEST_CASE("ui layout box column: sizes, spacing, padding, stretch and alignment", "[ui]")
{
    UI::Root root({100, 200});
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    box->SetSpacing(5);
    box->SetPadding({1, 2, 3, 4});
    UI::Box& content = static_cast<UI::Box&>(root.SetContent(std::move(box)));
    UI::Widget& a = AddLeaf(content, 10, 4, Params(1, UI::Align::Start));
    UI::Widget& b = AddLeaf(content, 20, 6, Params(2, UI::Align::Center));
    UI::Widget& c = AddLeaf(content, 5, 8, Params(0, UI::Align::End));
    UI::Widget& d = AddLeaf(content, 7, 3, Params(0, UI::Align::Fill));

    CHECK(content.Measure(UI::Unbounded) == UI::Size{20 + 4, 4 + 6 + 8 + 3 + 15 + 6});
    root.Layout();
    // Inner: x 1..97 (96 wide), y 2..196; natural 21 + 15 = 36, so 158 left over for weights 1
    // and 2: 52 and 105, and the odd pixel to the first.
    CHECK(BoundsOf(a) == Box4{1, 2, 10, 4 + 53});
    CHECK(BoundsOf(b) == Box4{1 + (96 - 20) / 2, 2 + 57 + 5, 20, 6 + 105});
    CHECK(BoundsOf(c) == Box4{1 + 96 - 5, 2 + 57 + 5 + 111 + 5, 5, 8});
    CHECK(BoundsOf(d) == Box4{1, 2 + 57 + 5 + 111 + 5 + 8 + 5, 96, 3});
}

TEST_CASE("ui layout box row: natural widths, stretch, cross alignment", "[ui]")
{
    UI::Root root({200, 50});
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    box->SetSpacing(4);
    box->SetPadding({2, 3, 2, 3});
    UI::Box& content = static_cast<UI::Box&>(root.SetContent(std::move(box)));
    UI::Widget& a = AddLeaf(content, 30, 10, Params(0, UI::Align::Start));
    UI::Widget& b = AddLeaf(content, 40, 20, Params(1, UI::Align::Center));
    UI::Widget& c = AddLeaf(content, 20, 8, Params(1, UI::Align::End));
    UI::Widget& d = AddLeaf(content, 10, 5, Params(0, UI::Align::Fill));

    CHECK(content.Measure(UI::Unbounded) == UI::Size{100 + 12 + 4, 20 + 6});
    root.Layout();
    // 196 inner, natural 100 + 12: 84 left over for two equal weights, 42 each.
    CHECK(BoundsOf(a) == Box4{2, 3, 30, 10});
    CHECK(BoundsOf(b) == Box4{2 + 30 + 4, 3 + (44 - 20) / 2, 40 + 42, 20});
    CHECK(BoundsOf(c) == Box4{2 + 30 + 4 + 82 + 4, 3 + 44 - 8, 20 + 42, 8});
    CHECK(BoundsOf(d) == Box4{2 + 30 + 4 + 82 + 4 + 62 + 4, 3, 10, 44});
}

TEST_CASE("ui layout box hidden children take no space and no spacing", "[ui]")
{
    UI::Box column(UI::Box::Direction::Column);
    column.SetSpacing(10);
    UI::Widget& a = AddLeaf(column, 10, 10);
    UI::Widget& hidden = AddLeaf(column, 99, 99);
    UI::Widget& c = AddLeaf(column, 10, 10);
    hidden.SetVisible(false);
    CHECK(column.Measure(UI::Unbounded) == UI::Size{10, 30});
    column.Arrange({0, 0, 50, 100});
    CHECK(BoundsOf(a) == Box4{0, 0, 50, 10});
    CHECK(BoundsOf(c) == Box4{0, 20, 50, 10});
    hidden.SetVisible(true);
    CHECK(column.Measure(UI::Unbounded) == UI::Size{99, 129 + 10});
}

TEST_CASE("ui layout box never shrinks a child below its measure", "[ui]")
{
    UI::Box column(UI::Box::Direction::Column);
    UI::Widget& fill = AddLeaf(column, 100, 10, Params(0, UI::Align::Fill));
    UI::Widget& centred = AddLeaf(column, 100, 10, Params(0, UI::Align::Center));
    UI::Widget& tall = AddLeaf(column, 10, 500, Params(1, UI::Align::Start));
    column.Arrange({0, 0, 40, 60});
    CHECK(BoundsOf(fill) == Box4{0, 0, 100, 10});
    CHECK(BoundsOf(centred) == Box4{-30, 10, 100, 10});
    // Past the bottom; the box's clip cuts it.
    CHECK(BoundsOf(tall) == Box4{0, 20, 10, 500});

    UI::Box row(UI::Box::Direction::Row);
    UI::Widget& wide = AddLeaf(row, 300, 10, Params(1, UI::Align::Fill));
    UI::Widget& next = AddLeaf(row, 50, 10, Params(0, UI::Align::Fill));
    row.Arrange({0, 0, 100, 5});
    CHECK(BoundsOf(wide) == Box4{0, 0, 300, 10});
    CHECK(BoundsOf(next) == Box4{300, 0, 50, 10});
}

TEST_CASE("ui layout box stretch is exact: the shares add up to the space", "[ui]")
{
    std::mt19937 random(7);
    for (int round = 0; round < 500; ++round)
    {
        const bool row = random() % 2 == 0;
        UI::Box box(row ? UI::Box::Direction::Row : UI::Box::Direction::Column);
        const int32_t spacing = static_cast<int32_t>(random() % 6);
        box.SetSpacing(spacing);
        const auto count = static_cast<int32_t>(1 + random() % 6);
        std::vector<UI::Widget*> children;
        int32_t weights = 0;
        int32_t natural = 0;
        for (int32_t index = 0; index < count; ++index)
        {
            const auto size = static_cast<int32_t>(1 + random() % 30);
            const auto weight = static_cast<int32_t>(random() % 4);
            weights += weight;
            natural += size;
            children.push_back(&AddLeaf(box, row ? size : 5, row ? 5 : size,
                                        Params(weight, UI::Align::Fill)));
        }
        natural += spacing * (count - 1);
        const int32_t space = natural + static_cast<int32_t>(random() % 200);
        box.Arrange(row ? Graphics::Rectangle{0, 0, space, 9} : Graphics::Rectangle{0, 0, 9, space});
        int32_t cursor = 0;
        int32_t used = 0;
        for (UI::Widget* child : children)
        {
            const Graphics::Rectangle bounds = child->Bounds();
            const int32_t start = row ? bounds.x : bounds.y;
            const int32_t length = row ? bounds.width : bounds.height;
            CHECK(start == cursor);
            cursor = start + length + spacing;
            used += length;
        }
        INFO("round " << round);
        CHECK(used + spacing * (count - 1) == (weights > 0 ? space : natural));
    }
}

TEST_CASE("ui layout flow wraps, spaces both ways and centres each line", "[ui]")
{
    UI::Flow flow;
    flow.SetSpacing(6, 10);
    flow.SetPadding({1, 2, 3, 4});
    UI::Widget& a = AddLeaf(flow, 40, 10);
    UI::Widget& b = AddLeaf(flow, 40, 20);
    UI::Widget& c = AddLeaf(flow, 40, 8);
    UI::Widget& d = AddLeaf(flow, 30, 30);
    // Inner width 130: a and b fit (86), c would end at 132.
    flow.Arrange({0, 0, 134, 200});
    CHECK(BoundsOf(a) == Box4{1, 2 + 5, 40, 10});
    CHECK(BoundsOf(b) == Box4{1 + 46, 2, 40, 20});
    CHECK(BoundsOf(c) == Box4{1, 2 + 20 + 10 + 11, 40, 8});
    CHECK(BoundsOf(d) == Box4{1 + 46, 2 + 20 + 10, 30, 30});
    CHECK(flow.Measure(134) == UI::Size{86 + 4, 20 + 10 + 30 + 6});
    // Unbounded: one line.
    CHECK(flow.Measure(UI::Unbounded) == UI::Size{40 * 3 + 30 + 18 + 4, 30 + 6});
}

TEST_CASE("ui layout flow against a model, with items wider than the line", "[ui]")
{
    std::mt19937 random(11);
    for (int round = 0; round < 300; ++round)
    {
        UI::Flow flow;
        const auto h_gap = static_cast<int32_t>(random() % 9);
        const auto v_gap = static_cast<int32_t>(random() % 9);
        flow.SetSpacing(h_gap, v_gap);
        struct Item
        {
            UI::Widget* widget;
            int32_t width;
            int32_t height;
        };
        std::vector<Item> items;
        const auto count = static_cast<int32_t>(random() % 12);
        for (int32_t index = 0; index < count; ++index)
        {
            const auto width = static_cast<int32_t>(1 + random() % 70);
            const auto height = static_cast<int32_t>(1 + random() % 40);
            items.push_back({&AddLeaf(flow, width, height), width, height});
        }
        const auto line_width = static_cast<int32_t>(random() % 160);
        flow.Arrange({0, 0, line_width, 500});

        // The model: fill a line while it fits, at least one item per line.
        int32_t y = 0;
        int32_t widest = 0;
        size_t index = 0;
        while (index < items.size())
        {
            int32_t x = 0;
            int32_t height = 0;
            size_t end = index;
            while (end < items.size())
            {
                const int32_t next = end == index ? items[end].width : x + h_gap + items[end].width;
                if (end != index && next > line_width)
                {
                    break;
                }
                x = next;
                height = std::max(height, items[end].height);
                ++end;
            }
            int32_t cursor = 0;
            for (size_t item = index; item < end; ++item)
            {
                INFO("round " << round << " item " << item);
                CHECK(BoundsOf(*items[item].widget) ==
                      Box4{cursor, y + (height - items[item].height) / 2, items[item].width,
                           items[item].height});
                cursor += items[item].width + h_gap;
            }
            widest = std::max(widest, x);
            y += height + (end < items.size() ? v_gap : 0);
            index = end;
        }
        CHECK(flow.Measure(line_width) == UI::Size{widest, y});
    }
}

TEST_CASE("ui layout stack: every child fills it, and it measures the largest", "[ui]")
{
    UI::Stack stack;
    UI::Widget& a = AddLeaf(stack, 30, 10);
    UI::Widget& b = AddLeaf(stack, 20, 40);
    UI::Widget& hidden = AddLeaf(stack, 500, 500);
    hidden.SetVisible(false);
    CHECK(stack.Measure(UI::Unbounded) == UI::Size{30, 40});
    stack.Arrange({5, 6, 70, 80});
    CHECK(BoundsOf(stack) == Box4{5, 6, 70, 80});
    CHECK(BoundsOf(a) == Box4{0, 0, 70, 80});
    CHECK(BoundsOf(b) == Box4{0, 0, 70, 80});
    CHECK(BoundsOf(hidden) == Box4{0, 0, 0, 0});
}

TEST_CASE("ui layout a box measures children at the width it passes down", "[ui]")
{
    UI::Box column(UI::Box::Direction::Column);
    column.SetPadding({5, 0, 5, 0});
    column.Add(std::make_unique<Leaf>(UI::Size{100, 100}, true));
    column.Add(std::make_unique<Leaf>(UI::Size{50, 20}, true));
    // 80 inner: ceil(10000 / 80) = 125 and ceil(1000 / 80) = 13.
    CHECK(column.Measure(90) == UI::Size{90, 138});
    column.Arrange({0, 0, 90, 300});
    CHECK(BoundsOf(*column.ChildAt(0)) == Box4{5, 0, 80, 125});
    CHECK(BoundsOf(*column.ChildAt(1)) == Box4{5, 125, 80, 13});
    // Unbounded asks for the natural size.
    CHECK(column.Measure(UI::Unbounded) == UI::Size{110, 120});
}

TEST_CASE("ui layout zero, negative and huge sizes are safe", "[ui]")
{
    UI::Box box(UI::Box::Direction::Column);
    box.SetSpacing(-5);
    box.SetPadding({-1, -2, -3, -4});
    UI::Widget& child = AddLeaf(box, 10, 10);
    box.Arrange({3, 4, -50, -60});
    CHECK(BoundsOf(box) == Box4{3, 4, 0, 0});
    CHECK(BoundsOf(child) == Box4{0, 0, 10, 10});
    CHECK(box.Measure(-7) == UI::Size{10, 10});
    CHECK(box.Measure(0) == UI::Size{10, 10});

    UI::Box huge(UI::Box::Direction::Row);
    huge.SetSpacing(INT32_MAX);
    huge.SetPadding({INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX});
    UI::Widget& a = AddLeaf(huge, INT32_MAX, INT32_MAX, Params(INT32_MAX, UI::Align::Fill));
    UI::Widget& b = AddLeaf(huge, INT32_MAX, INT32_MAX, Params(INT32_MAX, UI::Align::Center));
    CHECK(huge.Measure(UI::Unbounded) == UI::Size{INT32_MAX, INT32_MAX});
    huge.Arrange({INT32_MAX, INT32_MIN, INT32_MAX, INT32_MAX});
    CHECK(a.Bounds().width == INT32_MAX);
    CHECK(b.Bounds().x == INT32_MAX);

    UI::GridLayout grid;
    grid.SetMinimumColumnWidth(INT32_MAX);
    grid.SetGaps(INT32_MAX, INT32_MAX);
    AddLeaf(grid, 1, INT32_MAX);
    AddLeaf(grid, 1, INT32_MAX);
    CHECK(grid.Measure(INT32_MAX).height == INT32_MAX);
    grid.Arrange({0, 0, INT32_MAX, INT32_MAX});

    UI::Flow flow;
    flow.SetSpacing(INT32_MAX, INT32_MAX);
    AddLeaf(flow, INT32_MAX, INT32_MAX);
    AddLeaf(flow, INT32_MAX, INT32_MAX);
    CHECK(flow.Measure(UI::Unbounded) == UI::Size{INT32_MAX, INT32_MAX});
    CHECK(flow.Measure(10) == UI::Size{INT32_MAX, INT32_MAX});
    flow.Arrange({0, 0, 10, 10});
}

TEST_CASE("ui layout a pass over a deep tree measures a bounded number of times", "[ui]")
{
    constexpr int Depth = 40;
    for (const int kind : {0, 1, 2, 3})
    {
        int measures = 0;
        UI::Root root({600, 400});
        UI::Widget* parent = nullptr;
        int widgets = 0;
        for (int level = 0; level < Depth; ++level)
        {
            std::unique_ptr<UI::Widget> container;
            switch (kind)
            {
            case 0:
                container = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                break;
            case 1:
                container = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                break;
            case 2:
                container = std::make_unique<UI::GridLayout>();
                break;
            default:
                container = std::make_unique<UI::Flow>();
                break;
            }
            UI::Widget& added =
                parent == nullptr ? root.SetContent(std::move(container))
                                  : parent->Add(std::move(container));
            added.Add(std::make_unique<Leaf>(UI::Size{10, 10}, true, &measures));
            added.Add(std::make_unique<Leaf>(UI::Size{20, 10}, false, &measures));
            UI::LayoutParams params;
            params.stretch = 1;
            added.SetLayout(params);
            widgets += 3;
            parent = &added;
        }
        root.Layout();
        INFO("kind " << kind << ", " << widgets << " widgets, " << measures << " measures");
        // Linear in widgets times depth at worst; an exponential pass would never end.
        CHECK(measures <= 8 * widgets * Depth);
        CHECK(measures >= widgets / 3);
    }
}

TEST_CASE("ui layout is pending after every structural change and costs nothing when repeated",
          "[ui]")
{
    UI::Root root({200, 200});
    UI::Widget& content = root.SetContent(std::make_unique<UI::Box>(UI::Box::Direction::Column));
    UI::Widget& child = AddLeaf(content, 10, 10);
    root.Layout();
    root.Paint(*std::make_unique<Graphics::Surface>(200, 200), 0);
    REQUIRE_FALSE(root.NeedsLayout());
    REQUIRE_FALSE(root.HasDamage());

    SECTION("an unchanged layout damages nothing")
    {
        content.InvalidateLayout();
        root.Layout();
        CHECK_FALSE(root.NeedsLayout());
        CHECK_FALSE(root.HasDamage());
    }
    SECTION("a hidden child, an added child, a removed child, a changed spacing")
    {
        child.SetVisible(false);
        CHECK(root.NeedsLayout());
        root.Layout();
        child.SetVisible(true);
        root.Layout();
        UI::Widget& added = AddLeaf(content, 5, 5);
        CHECK(root.NeedsLayout());
        root.Layout();
        CHECK(root.HasDamage());
        CHECK(content.Remove(added) != nullptr);
        CHECK(root.NeedsLayout());
        root.Layout();
        static_cast<UI::Box&>(content).SetSpacing(3);
        CHECK(root.NeedsLayout());
    }
    SECTION("a resize")
    {
        root.Resize({300, 100});
        CHECK(root.NeedsLayout());
        root.Layout();
        CHECK(BoundsOf(content) == Box4{0, 0, 300, 100});
        CHECK(BoundsOf(child) == Box4{0, 0, 300, 10});
    }
}

TEST_CASE("ui layout a child that removes its siblings while arranged leaves no dead pointer",
          "[ui]")
{
    // Outside a root a removed widget is freed at once; the box must not touch it.
    class Remover : public UI::Widget
    {
    public:
        explicit Remover(UI::Widget** victim) : m_victim(victim)
        {
        }

        UI::Size Measure(int32_t) override
        {
            return {5, 5};
        }

        void Arrange(const Graphics::Rectangle& bounds) override
        {
            Widget::Arrange(bounds);
            if (*m_victim != nullptr && Parent() != nullptr)
            {
                UI::Widget* victim = *m_victim;
                *m_victim = nullptr;
                Parent()->Remove(*victim);
            }
        }

    private:
        UI::Widget** m_victim;
    };

    for (const auto direction : {UI::Box::Direction::Row, UI::Box::Direction::Column})
    {
        UI::Box box(direction);
        UI::Widget* victim = nullptr;
        box.Add(std::make_unique<Remover>(&victim));
        victim = &AddLeaf(box, 7, 7);
        AddLeaf(box, 9, 9);
        box.Arrange({0, 0, 100, 100});
        CHECK(box.ChildCount() == 2);
    }

    // Inside a root it stays alive until the pass ends, and Remove then returns null.
    UI::Root root({100, 100});
    UI::Widget* victim = nullptr;
    UI::Widget& content = root.SetContent(std::make_unique<UI::Box>(UI::Box::Direction::Column));
    content.Add(std::make_unique<Remover>(&victim));
    victim = &AddLeaf(content, 7, 7);
    AddLeaf(content, 9, 9);
    root.Layout();
    CHECK(content.ChildCount() == 2);
    // The removal asked for another layout; the pass that removed it still placed the sibling
    // below the removed widget.
    CHECK(root.NeedsLayout());
    root.Layout();
    CHECK(BoundsOf(*content.ChildAt(1)).y == 5);
}

namespace
{

void Collect(const UI::Widget& widget, int32_t x, int32_t y, std::vector<Box4>& out)
{
    const Graphics::Rectangle bounds = widget.Bounds();
    out.push_back({x + bounds.x, y + bounds.y, bounds.width, bounds.height});
    for (size_t index = 0; index < widget.ChildCount(); ++index)
    {
        Collect(*widget.ChildAt(index), x + bounds.x, y + bounds.y, out);
    }
}

std::vector<Box4> ScaledTree(int32_t scale, int32_t width)
{
    UI::Root root({width * scale / 1000, 300 * scale / 1000});
    root.SetScale(scale);
    auto outer = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    outer->SetSpacing(6);
    outer->SetPadding({5, 3, 7, 9});
    UI::Widget& content = root.SetContent(std::move(outer));
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    row->SetSpacing(4);
    row->SetPadding({1, 2, 3, 4});
    UI::Widget& row_ref = content.Add(std::move(row));
    row_ref.SetLayout(Params(0, UI::Align::Fill));
    row_ref.Add(std::make_unique<DesignLeaf>(30, 12)).SetLayout(Params(1, UI::Align::Center));
    row_ref.Add(std::make_unique<DesignLeaf>(17, 20)).SetLayout(Params(0, UI::Align::End));
    auto flow = std::make_unique<UI::Flow>();
    flow->SetSpacing(5, 8);
    flow->SetPadding({2, 2, 2, 2});
    UI::Widget& flow_ref = content.Add(std::move(flow));
    flow_ref.SetLayout(Params(0, UI::Align::Fill));
    for (int32_t index = 0; index < 5; ++index)
    {
        flow_ref.Add(std::make_unique<DesignLeaf>(40 + index, 10));
    }
    auto grid = std::make_unique<UI::GridLayout>();
    grid->SetMinimumColumnWidth(60);
    grid->SetGaps(6, 10);
    grid->SetPadding({4, 0, 4, 0});
    UI::Widget& grid_ref = content.Add(std::move(grid));
    grid_ref.SetLayout(Params(1, UI::Align::Fill));
    for (int32_t index = 0; index < 4; ++index)
    {
        grid_ref.Add(std::make_unique<DesignLeaf>(20, 14 + index));
    }
    root.Layout();
    std::vector<Box4> boxes;
    Collect(*root.Content(), 0, 0, boxes);
    return boxes;
}

} // namespace

TEST_CASE("ui layout at a whole scale is the 100% tree times the scale, within a pixel", "[ui]")
{
    const std::vector<Box4> base = ScaledTree(1000, 220);
    REQUIRE(base.size() == 1 + 1 + 2 + 1 + 5 + 1 + 4);
    // The two built scales. At 300% and 400% the grid's equal columns can differ by a factor's
    // worth of remainder pixels from the 100% ones.
    for (const int32_t scale : {1000, 2000})
    {
        INFO("scale " << scale);
        const std::vector<Box4> scaled = ScaledTree(scale, 220);
        REQUIRE(scaled.size() == base.size());
        const int32_t factor = scale / 1000;
        for (size_t index = 0; index < base.size(); ++index)
        {
            INFO("node " << index);
            const Box4& a = base[index];
            const Box4& b = scaled[index];
            CHECK(std::abs(b.x - a.x * factor) <= 1);
            CHECK(std::abs(b.y - a.y * factor) <= 1);
            CHECK(std::abs(b.x + b.width - (a.x + a.width) * factor) <= 1);
            CHECK(std::abs(b.y + b.height - (a.y + a.height) * factor) <= 1);
        }
    }
}

TEST_CASE("ui root: Px, the scale and the text scale it implies", "[ui]")
{
    UI::Root root({100, 100});
    CHECK(root.Scale() == 1000);
    CHECK(root.Px(7) == 7);
    UI::Widget& content = root.SetContent(std::make_unique<UI::Stack>());
    CHECK(content.Px(7) == 7);
    CHECK(content.TextScale() == 1000);
    CHECK(content.TextStyle(UI::TypeRole::Heading).line_px == 20);
    root.Layout();
    root.SetScale(2000);
    CHECK(root.Scale() == 2000);
    CHECK(root.Px(7) == 14);
    CHECK(root.Px(0) == 0);
    CHECK(content.Px(7) == 14);
    CHECK(content.TextScale() == 2000);
    CHECK(content.TextStyle(UI::TypeRole::Heading).line_px == 40);
    CHECK(root.NeedsLayout());
    root.SetTextScale(1500);
    CHECK(content.TextScale() == 3000);
    root.SetScale(0);
    CHECK(root.Scale() == 1000);
    CHECK(content.TextScale() == 1500);
    UI::Stack loose;
    CHECK(loose.Px(7) == 7);
    CHECK(loose.Scale() == 1000);
}
