#include <catch2/catch_test_macros.hpp>

#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/root.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

namespace
{

using Graphics::Rectangle;

constexpr int32_t Width = 48;
constexpr int32_t Height = 36;
constexpr uint32_t Poison = 0x00FF00FF;

uint32_t Hash(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t value = a * 2654435761U ^ (b + 0x9E3779B9U) * 40503U ^ (c * 2246822519U + 374761393U);
    value ^= value >> 15;
    value *= 2246822519U;
    value ^= value >> 13;
    return value;
}

Graphics::Color RowColor(const UI::Theme& theme, uint32_t key, int64_t row)
{
    return Graphics::Rgb(Hash(key, static_cast<uint32_t>(row), theme.accent) >> 8,
                         Hash(key, static_cast<uint32_t>(row), theme.accent) >> 16,
                         Hash(key, static_cast<uint32_t>(row), theme.accent));
}

Graphics::Color ColumnColor(const UI::Theme& theme, uint32_t key, int64_t column)
{
    return Graphics::Rgb(Hash(key + 1, static_cast<uint32_t>(column), theme.raised),
                         Hash(key + 1, static_cast<uint32_t>(column), theme.raised) >> 9,
                         Hash(key + 1, static_cast<uint32_t>(column), theme.raised) >> 17);
}

bool Contains(const Rectangle& rectangle, int64_t x, int64_t y)
{
    return x >= rectangle.x && y >= rectangle.y &&
           x < static_cast<int64_t>(rectangle.x) + rectangle.width &&
           y < static_cast<int64_t>(rectangle.y) + rectangle.height;
}

// A container that paints nothing and keeps whatever bounds it is given.
class Group : public UI::Widget
{
};

// Paints a pattern that is a function of its own coordinates and the theme, so a wrong
// translation, clip or colour shows in the pixels. With `overdraw` it also draws loudly around
// its bounds, which only a lost clip lets through.
class Block : public UI::Widget
{
public:
    explicit Block(uint32_t id, UI::Size preferred = {0, 0}, bool opaque = true,
                   bool overdraw = true)
        : m_id(id), m_seed(0), m_patch{0, 0, 0, 0}, m_patch_color(0), m_preferred(preferred),
          m_opaque(opaque), m_overdraw(overdraw)
    {
    }

    uint32_t Id() const
    {
        return m_id;
    }

    void SetSeed(uint32_t seed)
    {
        m_seed = seed;
        Invalidate();
    }

    void SetPatch(const Rectangle& patch, Graphics::Color color)
    {
        Invalidate(m_patch);
        m_patch = patch;
        m_patch_color = color;
        Invalidate(m_patch);
    }

    void SetPreferred(UI::Size preferred)
    {
        m_preferred = preferred;
        InvalidateLayout();
    }

    UI::Size Measure(int32_t) override
    {
        return m_preferred;
    }

    // What an opaque block shows at a local pixel.
    uint32_t PixelAt(const UI::Theme& theme, int64_t x, int64_t y) const
    {
        if (Contains(m_patch, x, y))
        {
            return m_patch_color & Graphics::ColorMask;
        }
        if (x % 7 == 0)
        {
            return ColumnColor(theme, m_id + m_seed, x) & Graphics::ColorMask;
        }
        return RowColor(theme, m_id + m_seed, y) & Graphics::ColorMask;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const Rectangle clip = canvas.Clip();
        if (clip.width <= 0 || clip.height <= 0)
        {
            return;
        }
        const int64_t left = clip.x - canvas.OriginX();
        const int64_t top = clip.y - canvas.OriginY();
        const uint32_t alpha = m_opaque ? 255 : 100;
        for (int64_t row = top; row < top + clip.height; ++row)
        {
            canvas.DrawHorizontalLine(static_cast<int32_t>(left), static_cast<int32_t>(row),
                                      clip.width,
                                      Graphics::WithAlpha(RowColor(context.theme, m_id + m_seed, row),
                                                          alpha));
        }
        for (int64_t column = left; column < left + clip.width; ++column)
        {
            if (column % 7 == 0)
            {
                canvas.DrawVerticalLine(
                    static_cast<int32_t>(column), static_cast<int32_t>(top), clip.height,
                    Graphics::WithAlpha(ColumnColor(context.theme, m_id + m_seed, column), alpha));
            }
        }
        if (m_patch.width > 0 && m_patch.height > 0)
        {
            canvas.FillRectangle(m_patch, Graphics::WithAlpha(m_patch_color, alpha));
        }
        const Rectangle bounds = Bounds();
        if (m_overdraw && bounds.width < 100000 && bounds.height < 100000)
        {
            const Graphics::Color loud = Graphics::Rgb(255, 0, 0);
            canvas.FillRectangle({-64, -64, bounds.width + 128, 64}, loud);
            canvas.FillRectangle({-64, bounds.height, bounds.width + 128, 64}, loud);
            canvas.FillRectangle({-64, 0, 64, bounds.height}, loud);
            canvas.FillRectangle({bounds.width, 0, 64, bounds.height}, loud);
        }
    }

private:
    uint32_t m_id;
    uint32_t m_seed;
    Rectangle m_patch;
    Graphics::Color m_patch_color;
    UI::Size m_preferred;
    bool m_opaque;
    bool m_overdraw;
};

// The picture by definition, one pixel at a time: the last widget in paint order whose own
// bounds and ancestors' bounds hold the pixel. Opaque blocks only.
void Walk(const UI::Widget& widget, const UI::Theme& theme, int64_t x, int64_t y, int64_t origin_x,
          int64_t origin_y, int64_t left, int64_t top, int64_t right, int64_t bottom,
          uint32_t* pixel)
{
    if (!widget.Visible())
    {
        return;
    }
    const Rectangle bounds = widget.Bounds();
    const int64_t own_left = origin_x + bounds.x;
    const int64_t own_top = origin_y + bounds.y;
    left = std::max(left, own_left);
    top = std::max(top, own_top);
    right = std::min(right, own_left + bounds.width);
    bottom = std::min(bottom, own_top + bounds.height);
    if (x < left || x >= right || y < top || y >= bottom)
    {
        return;
    }
    if (const auto* block = dynamic_cast<const Block*>(&widget))
    {
        *pixel = block->PixelAt(theme, x - own_left, y - own_top);
    }
    for (size_t index = 0; index < widget.ChildCount(); ++index)
    {
        Walk(*widget.ChildAt(index), theme, x, y, own_left, own_top, left, top, right, bottom,
             pixel);
    }
}

uint32_t Expected(const UI::Root& root, int32_t x, int32_t y)
{
    uint32_t pixel = root.GetTheme().surface & Graphics::ColorMask;
    if (root.Content() != nullptr)
    {
        Walk(*root.Content(), root.GetTheme(), x, y, 0, 0, INT64_MIN, INT64_MIN, INT64_MAX,
             INT64_MAX, &pixel);
    }
    return pixel;
}

int Differences(const Graphics::Surface& a, const Graphics::Surface& b)
{
    int count = 0;
    for (int32_t y = 0; y < a.Height(); ++y)
    {
        for (int32_t x = 0; x < a.Width(); ++x)
        {
            count += a.PixelAt(x, y) != b.PixelAt(x, y) ? 1 : 0;
        }
    }
    return count;
}

int OracleDifferences(const UI::Root& root, const Graphics::Surface& surface)
{
    int count = 0;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            count += surface.PixelAt(x, y) != Expected(root, x, y) ? 1 : 0;
        }
    }
    return count;
}

// Pixels outside `painted` that differ between the two surfaces.
int OutsideDifferences(const Graphics::Surface& before, const Graphics::Surface& after,
                       const Graphics::Region& painted)
{
    int count = 0;
    for (int32_t y = 0; y < before.Height(); ++y)
    {
        for (int32_t x = 0; x < before.Width(); ++x)
        {
            if (!painted.Contains(x, y) && before.PixelAt(x, y) != after.PixelAt(x, y))
            {
                ++count;
            }
        }
    }
    return count;
}

Graphics::Surface Poisoned(int32_t width = Width, int32_t height = Height)
{
    Graphics::Surface surface(width, height);
    surface.Fill(Poison);
    return surface;
}

std::vector<UI::Widget*> AllWidgets(UI::Widget& root)
{
    std::vector<UI::Widget*> all{&root};
    for (size_t index = 0; index < all.size(); ++index)
    {
        for (size_t child = 0; child < all[index]->ChildCount(); ++child)
        {
            all.push_back(all[index]->ChildAt(child));
        }
    }
    return all;
}

const UI::Theme& ThemeNumber(uint32_t number)
{
    return UI::BaseTheme(static_cast<UI::ThemeId>(number % UI::ThemeCount));
}

// A tree of blocks under a plain group, changed at random. Every frame is checked three ways:
// nothing outside the painted damage moved, the damage paint equals painting everything, and,
// for opaque trees, both equal the definition.
class Scene
{
public:
    Scene(uint32_t seed, bool opaque)
        : m_random(seed), m_opaque(opaque), m_root({Width, Height}), m_surface(Poisoned()),
          m_next_id(1)
    {
        m_root.SetContent(std::make_unique<Group>());
        const uint32_t count = 3 + m_random() % 12;
        for (uint32_t index = 0; index < count; ++index)
        {
            AddRandom();
        }
        m_root.SetTheme(ThemeNumber(m_random()));
    }

    UI::Root& GetRoot()
    {
        return m_root;
    }

    int32_t Next(int32_t low, int32_t high)
    {
        return low + static_cast<int32_t>(m_random() % static_cast<uint32_t>(high - low + 1));
    }

    Rectangle RandomRectangle()
    {
        return {Next(-20, Width + 20), Next(-20, Height + 20), Next(-4, Width + 30),
                Next(-4, Height + 30)};
    }

    void AddRandom()
    {
        const std::vector<UI::Widget*> all = AllWidgets(*m_root.Content());
        if (all.size() > 30)
        {
            return;
        }
        UI::Widget* parent = all[m_random() % all.size()];
        auto block = std::make_unique<Block>(m_next_id++, UI::Size{0, 0}, m_opaque);
        block->Arrange(RandomRectangle());
        parent->Add(std::move(block));
    }

    void RandomOperation()
    {
        const std::vector<UI::Widget*> all = AllWidgets(*m_root.Content());
        UI::Widget* widget = all[m_random() % all.size()];
        const bool content = widget == m_root.Content();
        switch (m_random() % 9)
        {
        case 0:
        case 1:
            if (!content)
            {
                widget->Arrange(RandomRectangle());
            }
            break;
        case 2:
            if (!content)
            {
                widget->SetVisible(!widget->Visible());
            }
            break;
        case 3:
            if (auto* block = dynamic_cast<Block*>(widget))
            {
                block->SetSeed(m_random() % 5);
            }
            break;
        case 4:
            if (auto* block = dynamic_cast<Block*>(widget))
            {
                block->SetPatch({Next(-3, 30), Next(-3, 20), Next(0, 20), Next(0, 12)},
                                Graphics::Rgb(m_random(), m_random(), m_random()));
            }
            break;
        case 5:
            AddRandom();
            break;
        case 6:
            if (!content)
            {
                widget->Parent()->Remove(*widget);
            }
            break;
        case 7:
            if (m_random() % 3 == 0)
            {
                m_root.SetTheme(ThemeNumber(m_random()));
            }
            else
            {
                widget->Invalidate(RandomRectangle());
            }
            break;
        default:
            widget->Invalidate();
            break;
        }
        if (m_root.Damage().RectangleCount() > UI::Root::MaximumDamageRectangles)
        {
            m_problems |= 16;
        }
    }

    // Zero when the frame is right: 1 a pixel outside the painted damage moved, 2 the damage
    // paint differs from painting everything, 4 it differs from the definition, 8 damage is left,
    // 16 damage past the limit.
    int Frame()
    {
        int problems = m_problems;
        m_problems = 0;
        const Graphics::Surface before = m_surface;
        const Graphics::Region painted = m_root.Paint(m_surface, 0);
        problems |= m_root.HasDamage() ? 8 : 0;
        problems |= OutsideDifferences(before, m_surface, painted) != 0 ? 1 : 0;

        m_root.InvalidateAll();
        Graphics::Surface full = Poisoned();
        m_root.Paint(full, 0);
        problems |= Differences(m_surface, full) != 0 ? 2 : 0;
        if (m_opaque)
        {
            problems |= OracleDifferences(m_root, m_surface) != 0 ? 4 : 0;
        }
        return problems;
    }

private:
    std::mt19937 m_random;
    bool m_opaque;
    UI::Root m_root;
    Graphics::Surface m_surface;
    uint32_t m_next_id;
    int m_problems = 0;
};

} // namespace

TEST_CASE("ui paint damage painting equals a full repaint, in 1, 2 and 20 rectangles", "[ui]")
{
    constexpr uint32_t Trees = 1000;
    const uint32_t operations[3] = {1, 2, 20};
    for (uint32_t seed = 0; seed < Trees; ++seed)
    {
        const uint32_t per_frame = operations[seed % 3];
        // Translucent blocks only where the oracle is not asked: it is for opaque ones.
        Scene scene(seed, seed % 4 != 3);
        INFO("seed " << seed << ", " << per_frame << " operations per frame");
        REQUIRE(scene.Frame() == 0);
        for (int frame = 0; frame < 4; ++frame)
        {
            for (uint32_t operation = 0; operation < per_frame; ++operation)
            {
                scene.RandomOperation();
            }
            REQUIRE(scene.Frame() == 0);
        }
    }
}

namespace
{

// A chain `depth` levels deep, each block inside the one before, and after the chain a sibling
// at every level, painted after everything deeper. Returns the deepest block.
Block& BuildChain(UI::Root& root, int depth, bool bigger_than_parent)
{
    UI::Widget* parent = &root.SetContent(std::make_unique<Group>());
    std::vector<UI::Widget*> levels;
    Block* deepest = nullptr;
    int32_t width = Width;
    int32_t height = Height;
    for (int level = 0; level < depth; ++level)
    {
        auto block = std::make_unique<Block>(static_cast<uint32_t>(level + 1));
        if (bigger_than_parent)
        {
            block->Arrange({-2, -1, width + 6, height + 6});
        }
        else
        {
            width = std::max(width - 1, 3);
            height = std::max(height - 1, 3);
            block->Arrange({1, 1, width, height});
        }
        deepest = static_cast<Block*>(&parent->Add(std::move(block)));
        levels.push_back(parent);
        parent = deepest;
    }
    for (int level = depth - 1; level >= 0; --level)
    {
        auto sibling = std::make_unique<Block>(static_cast<uint32_t>(1000 + level));
        sibling->Arrange({level % 5, level % 7, 9, 9});
        levels[static_cast<size_t>(level)]->Add(std::move(sibling));
    }
    return *deepest;
}

} // namespace

TEST_CASE("ui paint a tree 40 and 120 deep clips and translates as a shallow one", "[ui]")
{
    for (const int depth : {1, 16, 17, 40, 120})
    {
        for (const bool bigger : {false, true})
        {
            INFO("depth " << depth << (bigger ? ", children bigger than their parents" : ""));
            UI::Root root({Width, Height});
            Block& deepest = BuildChain(root, depth, bigger);
            Graphics::Surface surface = Poisoned();
            root.Paint(surface, 0);
            CHECK(OracleDifferences(root, surface) == 0);

            // A change at the bottom repaints through every level's clip.
            const Graphics::Surface before = surface;
            deepest.SetSeed(9);
            const Graphics::Region painted = root.Paint(surface, 0);
            CHECK(OutsideDifferences(before, surface, painted) == 0);
            CHECK(OracleDifferences(root, surface) == 0);
            root.InvalidateAll();
            Graphics::Surface full = Poisoned();
            root.Paint(full, 0);
            CHECK(Differences(surface, full) == 0);
        }
    }
}

TEST_CASE("ui paint no widget paints outside its bounds or its ancestors' clips", "[ui]")
{
    // The overdrawing blocks paint red around themselves; none of it may show.
    for (const int depth : {3, 25})
    {
        UI::Root root({Width, Height});
        BuildChain(root, depth, true);
        Graphics::Surface surface = Poisoned();
        root.Paint(surface, 0);
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                REQUIRE(surface.PixelAt(x, y) != 0x00FF0000);
            }
        }
    }
}

TEST_CASE("ui paint damage is translated into the root's coordinates and clipped by the chain",
          "[ui]")
{
    UI::Root root({100, 100});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    UI::Widget& outer = content.Add(std::make_unique<Group>());
    outer.Arrange({10, 5, 50, 40});
    UI::Widget& inner = outer.Add(std::make_unique<Group>());
    inner.Arrange({3, 4, 30, 20});
    Block& block = static_cast<Block&>(inner.Add(std::make_unique<Block>(1)));
    block.Arrange({-2, 6, 100, 8});
    Graphics::Surface surface = Poisoned(100, 100);
    root.Paint(surface, 0);
    REQUIRE_FALSE(root.HasDamage());

    block.Invalidate({0, 0, 5, 5});
    CHECK(root.Damage() == Graphics::Region(Rectangle{13, 15, 3, 5}));
    root.Paint(surface, 0);

    // Wider than its parents: cut to inner (x 13..43) and outer (x 10..60).
    block.Invalidate();
    CHECK(root.Damage() == Graphics::Region(Rectangle{13, 15, 30, 8}));
    root.Paint(surface, 0);

    // Past a parent's bottom edge: inner ends at y 5 + 4 + 20 = 29.
    block.Arrange({0, 18, 5, 40});
    root.Paint(surface, 0);
    block.Invalidate();
    CHECK(root.Damage() == Graphics::Region(Rectangle{13, 27, 5, 2}));
    root.Paint(surface, 0);

    // Wholly outside a parent: nothing.
    block.Arrange({0, 25, 5, 5});
    root.Paint(surface, 0);
    block.Invalidate();
    CHECK_FALSE(root.HasDamage());
}

TEST_CASE("ui paint a changed rectangle repaints exactly that rectangle", "[ui]")
{
    UI::Root root({60, 40});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    Block& block = static_cast<Block&>(content.Add(std::make_unique<Block>(1)));
    block.Arrange({10, 10, 30, 20});
    Graphics::Surface surface = Poisoned(60, 40);
    root.Paint(surface, 0);

    const Graphics::Surface before = surface;
    block.SetPatch({4, 3, 6, 5}, Graphics::Rgb(1, 2, 3));
    const Graphics::Region painted = root.Paint(surface, 0);
    CHECK(painted == Graphics::Region(Rectangle{14, 13, 6, 5}));
    CHECK(OutsideDifferences(before, surface, painted) == 0);
    CHECK(surface.PixelAt(14, 13) == 0x00010203);
    CHECK(surface.PixelAt(19, 17) == 0x00010203);
    CHECK(surface.PixelAt(20, 17) != 0x00010203);

    // Moving the patch damages where it was and where it is.
    block.SetPatch({20, 12, 3, 3}, Graphics::Rgb(4, 5, 6));
    CHECK(root.Damage().RectangleCount() == 2);
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);
}

TEST_CASE("ui paint more than 16 rectangles of damage become their bounding box", "[ui]")
{
    UI::Root root({200, 200});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    Block& block = static_cast<Block&>(content.Add(std::make_unique<Block>(1)));
    block.Arrange({0, 0, 200, 200});
    Graphics::Surface surface = Poisoned(200, 200);
    root.Paint(surface, 0);

    for (int index = 0; index < 16; ++index)
    {
        block.Invalidate({index * 10, index * 10 + 3, 1, 1});
    }
    CHECK(root.Damage().RectangleCount() == 16);
    block.Invalidate({170, 190, 1, 1});
    CHECK(root.Damage() == Graphics::Region(Rectangle{0, 3, 171, 188}));

    // And it stays at most 16 however many more come.
    std::vector<Rectangle> points;
    for (int index = 0; index < 200; ++index)
    {
        const Rectangle point{(index * 37) % 199, (index * 91) % 199, 1, 1};
        points.push_back(point);
        block.Invalidate(point);
        REQUIRE(root.Damage().RectangleCount() <= UI::Root::MaximumDamageRectangles);
    }
    for (const Rectangle& point : points)
    {
        REQUIRE(root.Damage().Contains(point.x, point.y));
    }
    const Graphics::Region painted = root.Paint(surface, 0);
    CHECK(painted.RectangleCount() <= UI::Root::MaximumDamageRectangles);
    CHECK_FALSE(root.HasDamage());
}

TEST_CASE("ui paint damage stays until it is painted and is then cleared", "[ui]")
{
    UI::Root root({50, 50});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    Block& block = static_cast<Block&>(content.Add(std::make_unique<Block>(1)));
    block.Arrange({0, 0, 50, 50});
    CHECK(root.HasDamage());
    Graphics::Surface surface = Poisoned(50, 50);
    root.Paint(surface, 0);
    CHECK_FALSE(root.HasDamage());

    const Graphics::Surface painted = surface;
    const Graphics::Region idle = root.Paint(surface, 1000);
    CHECK(idle.Empty());
    CHECK(Differences(painted, surface) == 0);

    block.Invalidate({1, 1, 4, 4});
    CHECK(root.HasDamage());
    CHECK(root.HasDamage());
    root.Paint(surface, 0);
    CHECK_FALSE(root.HasDamage());

    // A surface smaller than the root is only drawn inside itself.
    Graphics::Surface small = Poisoned(20, 20);
    root.InvalidateAll();
    const Graphics::Region part = root.Paint(small, 0);
    CHECK(part == Graphics::Region(Rectangle{0, 0, 20, 20}));
}

TEST_CASE("ui paint a theme change repaints every pixel and no widget keeps a colour", "[ui]")
{
    for (uint32_t seed = 0; seed < 8; ++seed)
    {
        Scene scene(seed, true);
        REQUIRE(scene.Frame() == 0);
        for (uint32_t number = 0; number < UI::ThemeCount; ++number)
        {
            const UI::AccentId accent = static_cast<UI::AccentId>(number % UI::AccentCount);
            const UI::Theme theme = UI::WithAccent(ThemeNumber(number), accent);
            scene.GetRoot().SetTheme(theme);
            CHECK(scene.GetRoot().Damage() == Graphics::Region(Rectangle{0, 0, Width, Height}));
            REQUIRE(scene.Frame() == 0);
        }
    }

    // On a surface of a colour no theme paints, nothing of it is left after the repaint.
    UI::Root root({Width, Height});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    content.Add(std::make_unique<Block>(1)).Arrange({4, 4, 20, 20});
    for (uint32_t number = 0; number < UI::ThemeCount; ++number)
    {
        root.SetTheme(ThemeNumber(number));
        Graphics::Surface surface = Poisoned();
        root.Paint(surface, 0);
        int poison = 0;
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                poison += surface.PixelAt(x, y) == Poison ? 1 : 0;
            }
        }
        CHECK(poison == 0);
        CHECK(surface.PixelAt(0, 0) == (ThemeNumber(number).surface & Graphics::ColorMask));
    }
}

TEST_CASE("ui paint widgets far off the surface, huge or empty are safe", "[ui]")
{
    UI::Root root({Width, Height});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    const int32_t half = 1 << 30;
    // Spans the surface from far above and to its left; local coordinates start at 2^30.
    UI::Widget& huge = content.Add(std::make_unique<Block>(1));
    huge.Arrange({-half, -half, INT32_MAX, INT32_MAX});
    UI::Widget& near_edge = huge.Add(std::make_unique<Block>(2));
    near_edge.Arrange({half - 10, half - 5, 300, 300});
    UI::Widget& too_far = huge.Add(std::make_unique<Block>(3));
    too_far.Arrange({INT32_MAX - 5, INT32_MAX - 5, INT32_MAX, INT32_MAX});
    UI::Widget& before_it = content.Add(std::make_unique<Block>(4));
    before_it.Arrange({INT32_MIN, INT32_MIN, 10, 10});
    UI::Widget& empty = content.Add(std::make_unique<Block>(5));
    empty.Arrange({5, 5, 0, 0});
    UI::Widget& negative = content.Add(std::make_unique<Block>(6));
    negative.Arrange({5, 5, -40, -40});
    CHECK(negative.Bounds().width == 0);
    UI::Widget& nested = near_edge.Add(std::make_unique<Block>(7));
    nested.Arrange({INT32_MIN, 0, INT32_MAX, 100});

    Graphics::Surface surface = Poisoned();
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);

    for (UI::Widget* widget : {&huge, &near_edge, &too_far, &before_it, &empty, &nested})
    {
        widget->Invalidate();
        widget->Invalidate({INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX});
        widget->Invalidate({INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX});
        widget->SetVisible(false);
        widget->SetVisible(true);
    }
    const Graphics::Surface before = surface;
    const Graphics::Region painted = root.Paint(surface, 0);
    CHECK(OutsideDifferences(before, surface, painted) == 0);
    CHECK(OracleDifferences(root, surface) == 0);
    root.InvalidateAll();
    Graphics::Surface full = Poisoned();
    root.Paint(full, 0);
    CHECK(Differences(surface, full) == 0);
}

TEST_CASE("ui paint hidden widgets show nothing and damage nothing, then what they showed",
          "[ui]")
{
    UI::Root root({60, 40});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    UI::Widget& outer = content.Add(std::make_unique<Group>());
    outer.Arrange({5, 5, 40, 30});
    Block& block = static_cast<Block&>(outer.Add(std::make_unique<Block>(1)));
    block.Arrange({2, 2, 20, 10});
    Graphics::Surface surface = Poisoned(60, 40);
    root.Paint(surface, 0);

    block.SetVisible(false);
    CHECK(root.Damage() == Graphics::Region(Rectangle{7, 7, 20, 10}));
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);

    block.Invalidate();
    block.Invalidate({0, 0, 3, 3});
    CHECK_FALSE(root.HasDamage());

    block.SetVisible(true);
    CHECK(root.Damage() == Graphics::Region(Rectangle{7, 7, 20, 10}));
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);

    // Hiding an ancestor takes the child's damage with it, and the child's own flag is kept.
    outer.SetVisible(false);
    CHECK(root.Damage() == Graphics::Region(Rectangle{5, 5, 40, 30}));
    root.Paint(surface, 0);
    block.Invalidate();
    CHECK_FALSE(root.HasDamage());
    block.SetVisible(false);
    CHECK_FALSE(root.HasDamage());
    outer.SetVisible(true);
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);
}

TEST_CASE("ui paint ownership: add, remove, detach and a widget removed with damage pending",
          "[ui]")
{
    UI::Root root({60, 40});
    UI::Widget& content = root.SetContent(std::make_unique<Group>());
    Block& a = static_cast<Block&>(content.Add(std::make_unique<Block>(1)));
    a.Arrange({2, 2, 20, 20});
    Block& b = static_cast<Block&>(content.Add(std::make_unique<Block>(2)));
    b.Arrange({10, 10, 30, 20});
    Graphics::Surface surface = Poisoned(60, 40);
    root.Paint(surface, 0);

    CHECK(a.Parent() == &content);
    CHECK(content.ChildCount() == 2);
    CHECK(content.ChildAt(1) == &b);
    CHECK(content.ChildAt(2) == nullptr);
    CHECK(a.GetRoot() == &root);
    CHECK(content.GetRoot() == &root);

    // Damage pending for `b`, then `b` leaves: its old area is still repainted.
    b.Invalidate({0, 0, 5, 5});
    std::unique_ptr<UI::Widget> removed = content.Remove(b);
    REQUIRE(removed != nullptr);
    CHECK(removed.get() == &b);
    CHECK(b.Parent() == nullptr);
    CHECK(b.GetRoot() == nullptr);
    CHECK(content.ChildCount() == 1);
    CHECK(root.Damage().Contains(10, 10));
    CHECK(root.Damage().Contains(39, 29));
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);

    // A removed widget is detached and inert: it damages nothing and takes no layout.
    b.Invalidate();
    b.InvalidateLayout();
    b.SetVisible(false);
    b.SetVisible(true);
    b.Arrange({0, 0, 5, 5});
    CHECK_FALSE(root.HasDamage());
    CHECK_FALSE(root.NeedsLayout());
    CHECK(content.Remove(b) == nullptr);
    CHECK(a.Remove(b) == nullptr);

    // It comes back where it is arranged.
    b.Arrange({30, 20, 20, 15});
    content.Add(std::move(removed));
    CHECK(root.Damage().Contains(30, 20));
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);

    // A subtree built off the tree joins with its children and their bounds.
    auto branch = std::make_unique<Group>();
    branch->Arrange({0, 20, 30, 20});
    branch->Add(std::make_unique<Block>(9)).Arrange({1, 1, 10, 10});
    content.Add(std::move(branch));
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);
    CHECK(root.Content() == &content);
}

namespace
{

enum class Victim
{
    Itself,
    NextSibling,
    PreviousSibling,
    Parent,
    Grandparent,
};

// Removes a widget while it is being painted.
class Remover : public Block
{
public:
    Remover(uint32_t id, Victim victim, bool* returned_null)
        : Block(id), m_victim(victim), m_returned_null(returned_null)
    {
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        Block::Paint(canvas, context);
        if (m_done)
        {
            return;
        }
        m_done = true;
        UI::Widget* target = this;
        switch (m_victim)
        {
        case Victim::Itself:
            break;
        case Victim::NextSibling:
            target = Parent()->ChildAt(2);
            break;
        case Victim::PreviousSibling:
            target = Parent()->ChildAt(0);
            break;
        case Victim::Parent:
            target = Parent();
            break;
        case Victim::Grandparent:
            target = Parent()->Parent();
            break;
        }
        if (target != nullptr && target->Parent() != nullptr)
        {
            *m_returned_null = target->Parent()->Remove(*target) == nullptr;
        }
    }

private:
    Victim m_victim;
    bool* m_returned_null;
    bool m_done = false;
};

} // namespace

TEST_CASE("ui paint a widget removed while painting leaves no dead pointer and a right picture",
          "[ui]")
{
    for (const Victim victim : {Victim::Itself, Victim::NextSibling, Victim::PreviousSibling,
                                Victim::Parent, Victim::Grandparent})
    {
        UI::Root root({60, 40});
        UI::Widget& content = root.SetContent(std::make_unique<Group>());
        UI::Widget& outer = content.Add(std::make_unique<Group>());
        outer.Arrange({0, 0, 60, 40});
        UI::Widget& inner = outer.Add(std::make_unique<Group>());
        inner.Arrange({3, 3, 50, 30});
        bool returned_null = false;
        inner.Add(std::make_unique<Block>(1)).Arrange({0, 0, 20, 20});
        inner.Add(std::make_unique<Remover>(2, victim, &returned_null)).Arrange({5, 5, 30, 20});
        inner.Add(std::make_unique<Block>(3)).Arrange({10, 8, 30, 20});
        content.Add(std::make_unique<Block>(4)).Arrange({40, 0, 20, 40});

        Graphics::Surface surface = Poisoned(60, 40);
        root.Paint(surface, 0);
        CHECK(returned_null);
        // The pass that removed it left the area it showed damaged.
        CHECK(root.HasDamage());
        root.Paint(surface, 0);
        INFO("victim " << static_cast<int>(victim));
        CHECK(OracleDifferences(root, surface) == 0);
        CHECK_FALSE(root.HasDamage());
    }
}

TEST_CASE("ui paint content replaced while a frame is pending", "[ui]")
{
    UI::Root root({30, 20});
    root.SetContent(std::make_unique<Group>()).Add(std::make_unique<Block>(1)).Arrange({0, 0, 30, 20});
    Graphics::Surface surface = Poisoned(30, 20);
    root.Paint(surface, 0);
    UI::Widget& next = root.SetContent(std::make_unique<Group>());
    next.Add(std::make_unique<Block>(2)).Arrange({5, 5, 10, 10});
    CHECK(root.Content() == &next);
    root.Paint(surface, 0);
    CHECK(OracleDifferences(root, surface) == 0);
}

namespace
{

// Blocks under layouts, changed at random; only the equality of the two paints is checked, since
// the positions come from the layout.
class LayoutScene
{
public:
    explicit LayoutScene(uint32_t seed)
        : m_random(seed), m_root({Width + 10, Height + 6}), m_surface(Poisoned(Width + 10, Height + 6)),
          m_next_id(1)
    {
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetSpacing(Next(0, 4));
        column->SetPadding({Next(0, 3), Next(0, 3), Next(0, 3), Next(0, 3)});
        UI::Widget& content = m_root.SetContent(std::move(column));
        m_containers.push_back(&content);
        const int32_t sections = Next(2, 5);
        for (int32_t index = 0; index < sections; ++index)
        {
            std::unique_ptr<UI::Widget> section;
            switch (Next(0, 4))
            {
            case 0:
                section = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                static_cast<UI::Box&>(*section).SetSpacing(Next(0, 4));
                break;
            case 1:
                section = std::make_unique<UI::Flow>();
                static_cast<UI::Flow&>(*section).SetSpacing(Next(0, 4), Next(0, 4));
                break;
            case 2:
            {
                auto grid = std::make_unique<UI::GridLayout>();
                grid->SetMinimumColumnWidth(Next(5, 20));
                grid->SetGaps(Next(0, 4), Next(0, 4));
                section = std::move(grid);
                break;
            }
            case 3:
                section = std::make_unique<UI::Stack>();
                break;
            default:
                section = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                break;
            }
            m_containers.push_back(&content.Add(std::move(section)));
            for (int32_t block = 0; block < Next(1, 4); ++block)
            {
                AddBlock(*m_containers.back());
            }
        }
    }

    int32_t Next(int32_t low, int32_t high)
    {
        return low + static_cast<int32_t>(m_random() % static_cast<uint32_t>(high - low + 1));
    }

    void AddBlock(UI::Widget& parent)
    {
        auto block = std::make_unique<Block>(m_next_id++, UI::Size{Next(0, 25), Next(0, 15)});
        UI::LayoutParams params;
        params.stretch = Next(0, 2);
        params.span = Next(0, 5) == 0;
        params.align = static_cast<UI::Align>(Next(0, 3));
        block->SetLayout(params);
        parent.Add(std::move(block));
    }

    void RandomOperation()
    {
        UI::Widget* container = m_containers[m_random() % m_containers.size()];
        UI::Widget* child = container->ChildAt(m_random() % std::max<size_t>(container->ChildCount(), 1));
        switch (m_random() % 6)
        {
        case 0:
            if (auto* block = dynamic_cast<Block*>(child))
            {
                block->SetPreferred({Next(0, 40), Next(0, 20)});
            }
            break;
        case 1:
            if (child != nullptr)
            {
                child->SetVisible(!child->Visible());
            }
            break;
        case 2:
            AddBlock(*container);
            break;
        case 3:
            if (dynamic_cast<Block*>(child) != nullptr && container->ChildCount() > 1)
            {
                container->Remove(*child);
            }
            break;
        case 4:
            m_root.Resize({Next(10, Width + 30), Next(8, Height + 20)});
            break;
        default:
            if (auto* block = dynamic_cast<Block*>(child))
            {
                block->SetSeed(m_random() % 4);
            }
            break;
        }
    }

    int Frame()
    {
        const Graphics::Surface before = m_surface;
        if (m_surface.Width() != m_root.GetSize().width ||
            m_surface.Height() != m_root.GetSize().height)
        {
            m_surface = Poisoned(m_root.GetSize().width, m_root.GetSize().height);
            m_root.InvalidateAll();
        }
        const Graphics::Region painted = m_root.Paint(m_surface, 0);
        const bool resized =
            m_surface.Width() != before.Width() || m_surface.Height() != before.Height();
        const bool outside = resized || OutsideDifferences(before, m_surface, painted) == 0;
        m_root.InvalidateAll();
        Graphics::Surface full = Poisoned(m_surface.Width(), m_surface.Height());
        m_root.Paint(full, 0);
        return (outside ? 0 : 1) | (Differences(m_surface, full) == 0 ? 0 : 2);
    }

private:
    std::mt19937 m_random;
    UI::Root m_root;
    Graphics::Surface m_surface;
    uint32_t m_next_id;
    std::vector<UI::Widget*> m_containers;
};

} // namespace

TEST_CASE("ui paint layouts that move widgets damage the old and the new places", "[ui]")
{
    for (uint32_t seed = 0; seed < 300; ++seed)
    {
        LayoutScene scene(seed);
        INFO("seed " << seed);
        REQUIRE(scene.Frame() == 0);
        for (int frame = 0; frame < 6; ++frame)
        {
            const int operations = 1 + frame % 3;
            for (int operation = 0; operation < operations; ++operation)
            {
                scene.RandomOperation();
            }
            INFO("frame " << frame);
            REQUIRE(scene.Frame() == 0);
        }
    }
}

namespace
{

struct Rig
{
    Rig() : host({Width, Height}), window(host)
    {
        UI::Widget& content = window.GetRoot().SetContent(std::make_unique<Group>());
        block = static_cast<Block*>(&content.Add(std::make_unique<Block>(1)));
        block->Arrange({4, 4, 30, 20});
    }

    UI::OffscreenHost host;
    UI::Window window;
    Block* block = nullptr;
};

} // namespace

TEST_CASE("ui paint a window asks for one frame at a time and none when idle", "[ui]")
{
    Rig rig;
    CHECK(rig.host.RequestCount() == 1);
    CHECK(rig.window.RequestOutstanding());
    CHECK(rig.host.TakeFrameReady());

    CHECK(rig.window.Frame(0));
    CHECK(rig.host.BeginFrameCount() == 1);
    REQUIRE(rig.host.Frames().size() == 1);
    CHECK(rig.host.Frames()[0] == Graphics::Region(Rectangle{0, 0, Width, Height}));
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);
    CHECK_FALSE(rig.window.RequestOutstanding());

    // Idle: a frame event with nothing to draw takes no surface and asks for nothing.
    CHECK_FALSE(rig.window.Frame(16));
    CHECK(rig.host.BeginFrameCount() == 1);
    CHECK(rig.host.RequestCount() == 1);
    CHECK_FALSE(rig.host.TakeFrameReady());

    // Many changes, one request.
    for (int index = 0; index < 5; ++index)
    {
        rig.block->Invalidate({index, index, 2, 2});
    }
    CHECK(rig.host.RequestCount() == 2);
    CHECK(rig.window.RequestOutstanding());
    CHECK(rig.host.TakeFrameReady());
    CHECK(rig.window.Frame(32));
    CHECK(rig.host.Frames().size() == 2);
    CHECK(rig.host.RequestCount() == 2);
    CHECK_FALSE(rig.window.RequestOutstanding());
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);

    // A layout alone asks for a frame, and ends without a surface when nothing moved.
    rig.window.GetRoot().Content()->InvalidateLayout();
    CHECK(rig.host.RequestCount() == 3);
    CHECK_FALSE(rig.window.Frame(48));
    CHECK(rig.host.BeginFrameCount() == 2);
    CHECK(rig.host.RequestCount() == 3);
}

TEST_CASE("ui paint the surface holds the last frame's pixels between frames", "[ui]")
{
    Rig rig;
    CHECK(rig.window.Frame(0));
    const Graphics::Surface first = rig.host.Compose();

    rig.block->SetPatch({2, 2, 4, 4}, Graphics::Rgb(9, 9, 9));
    CHECK(rig.window.Frame(1));
    REQUIRE(rig.host.Frames().size() == 2);
    // Only the damage was drawn; everything else is what the first frame left.
    CHECK(rig.host.Frames()[1] == Graphics::Region(Rectangle{6, 6, 4, 4}));
    CHECK(OutsideDifferences(first, rig.host.Compose(), rig.host.Frames()[1]) == 0);
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);
}

TEST_CASE("ui paint a null surface keeps the damage until the host signals again", "[ui]")
{
    Rig rig;
    CHECK(rig.window.Frame(0));
    rig.host.TakeFrameReady();

    rig.block->SetSeed(3);
    CHECK(rig.host.TakeFrameReady());
    rig.host.SetBeginFrameFails(true);
    CHECK_FALSE(rig.window.Frame(1));
    CHECK(rig.host.Frames().size() == 1);
    CHECK(rig.window.GetRoot().HasDamage());
    CHECK(rig.window.RequestOutstanding());
    CHECK_FALSE(rig.host.TakeFrameReady());

    // More damage while the host owes the event: still one request outstanding.
    const size_t requests = rig.host.RequestCount();
    rig.block->Invalidate({0, 0, 3, 3});
    rig.block->SetSeed(4);
    CHECK(rig.host.RequestCount() == requests);

    rig.host.SetBeginFrameFails(false);
    CHECK(rig.host.TakeFrameReady());
    CHECK(rig.window.Frame(2));
    CHECK_FALSE(rig.window.GetRoot().HasDamage());
    CHECK(rig.host.Frames().size() == 2);
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);
    CHECK(rig.host.RequestCount() == requests);
}

TEST_CASE("ui paint a resize and a theme change draw everything again", "[ui]")
{
    Rig rig;
    CHECK(rig.window.Frame(0));

    rig.host.Resize({Width + 12, Height + 7});
    rig.window.Resized();
    CHECK(rig.host.TakeFrameReady());
    CHECK(rig.window.Frame(1));
    CHECK(rig.host.Frames().back() ==
          Graphics::Region(Rectangle{0, 0, Width + 12, Height + 7}));
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);
    CHECK(rig.window.GetRoot().Content()->Bounds().width == Width + 12);

    rig.window.SetTheme(UI::BaseTheme(UI::ThemeId::ContrastLight));
    CHECK(rig.window.RequestOutstanding());
    CHECK(rig.window.Frame(2));
    CHECK(rig.host.Frames().back() ==
          Graphics::Region(Rectangle{0, 0, Width + 12, Height + 7}));
    CHECK(OracleDifferences(rig.window.GetRoot(), rig.host.Compose()) == 0);
}
