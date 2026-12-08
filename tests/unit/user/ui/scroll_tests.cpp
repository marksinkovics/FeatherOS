#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/tabs.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <memory>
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

constexpr int32_t Origin = 20;
constexpr int32_t Gutter = UI::ScrollView::Gutter;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

UI::LayoutParams Start()
{
    UI::LayoutParams params;
    params.align = UI::Align::Start;
    return params;
}

int32_t Channel(uint32_t color, int shift)
{
    return static_cast<int32_t>((color >> shift) & 0xFF);
}

// `color` at `alpha` of 255 over `back`, to within the blend's rounding.
void ExpectBlend(uint32_t actual, uint32_t color, uint32_t back, int32_t alpha)
{
    for (const int shift : {0, 8, 16})
    {
        const int32_t expected =
            Channel(back, shift) + (Channel(color, shift) - Channel(back, shift)) * alpha / 255;
        CHECK(std::abs(Channel(actual, shift) - expected) <= 1);
    }
}

// A widget of a fixed size that paints a pattern of 8 px cells only where it is asked to, so a
// painting outside the clip, or a missed repaint, shows.
class Block : public UI::Widget
{
public:
    Block(int32_t width, int32_t height, bool paints = true) : m_size{width, height}, m_paints(paints)
    {
    }

    void SetSize(UI::Size size)
    {
        m_size = size;
        InvalidateLayout();
        Invalidate();
    }

    UI::Size Measure(int32_t) override
    {
        return m_size;
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext&) override
    {
        if (!m_paints)
        {
            return;
        }
        const Rectangle clip = canvas.Clip();
        const int64_t left = int64_t{clip.x} - canvas.OriginX();
        const int64_t top = int64_t{clip.y} - canvas.OriginY();
        const int64_t right = left + clip.width;
        const int64_t bottom = top + clip.height;
        for (int64_t cy = top / 8; cy * 8 < bottom; ++cy)
        {
            for (int64_t cx = left / 8; cx * 8 < right; ++cx)
            {
                const uint32_t hash =
                    static_cast<uint32_t>(cx) * 2654435761U ^ static_cast<uint32_t>(cy) * 40503U;
                canvas.FillRectangle({static_cast<int32_t>(cx * 8), static_cast<int32_t>(cy * 8), 8, 8},
                                     0xFF000000U | (hash >> 8 & 0xFFU) << 16 |
                                         (hash >> 16 & 0xFFU) << 8 | (hash & 0xFFU));
            }
        }
    }

private:
    UI::Size m_size;
    bool m_paints;
};

class FocusBlock : public Block
{
public:
    using Block::Block;

    bool Focusable() const override
    {
        return true;
    }
};

// A window holding a scroll view at (20, 20), over a surface-coloured margin.
class Rig
{
public:
    explicit Rig(UI::Size view_size = {120, 80}, UI::ThemeId theme_id = UI::ThemeId::Dusk,
                 UI::Size window_size = {200, 160})
        : host(window_size), window(host), driver(host, window), theme(UI::BaseTheme(theme_id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetLayout(Start());
        scroll->SetPreferredSize(view_size);
        view = scroll.get();
        column->Add(std::move(scroll));
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
    }

    Block& UseBlock(int32_t width, int32_t height, bool paints = true)
    {
        auto block = std::make_unique<Block>(width, height, paints);
        Block& reference = *block;
        view->SetContent(std::move(block));
        driver.Settle();
        return reference;
    }

    template <typename T>
    T& Use(std::unique_ptr<T> content)
    {
        T& reference = *content;
        view->SetContent(std::move(content));
        driver.Settle();
        return reference;
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    uint32_t Surface() const
    {
        return Rgb(theme.surface);
    }

    Rectangle ViewRect() const
    {
        return view->Bounds();
    }

    // The vertical bar's gutter and the horizontal one, in window coordinates.
    Rectangle VerticalGutter() const
    {
        const Rectangle bounds = view->Bounds();
        return {bounds.x + view->ViewportSize().width, bounds.y, Gutter, view->ViewportSize().height};
    }

    Rectangle HorizontalGutter() const
    {
        const Rectangle bounds = view->Bounds();
        return {bounds.x, bounds.y + view->ViewportSize().height, view->ViewportSize().width, Gutter};
    }

    UI::ScrollView::Thumb VerticalThumb() const
    {
        return UI::ScrollView::ThumbFor(view->ViewportSize().height, view->ViewportSize().height,
                                        view->ContentSize().height, view->OffsetY());
    }

    UI::ScrollView::Thumb HorizontalThumb() const
    {
        return UI::ScrollView::ThumbFor(view->ViewportSize().width, view->ViewportSize().width,
                                        view->ContentSize().width, view->OffsetX());
    }

    void Wheel(int32_t x, int32_t y, int32_t dx, int32_t dy, uint8_t modifiers = 0)
    {
        UI::HostEvent event = Driver::Pointer(UI::HostEventKind::PointerScroll, x, y, modifiers);
        event.scroll_x = dx;
        event.scroll_y = dy;
        driver.Send(event);
    }

    // A wheel notch near the viewport's corner.
    void WheelInside(int32_t dx, int32_t dy, uint8_t modifiers = 0)
    {
        const Rectangle bounds = view->Bounds();
        Wheel(bounds.x + 10, bounds.y + 10, dx, dy, modifiers);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::ScrollView* view = nullptr;
};

__int128 Wide(int64_t value)
{
    return value;
}

} // namespace

TEST_CASE("ui scroll thumb: length and position are exact over many sizes", "[ui]")
{
    const int32_t tracks[] = {1, 10, 31, 32, 33, 60, 100, 500, 1000, 2000, 16000};
    const int32_t viewports[] = {0, 1, 10, 50, 100, 640, 1000};
    std::mt19937 random(11);
    int64_t cases = 0;
    for (const int32_t track : tracks)
    {
        for (const int32_t viewport : viewports)
        {
            const std::vector<int64_t> contents = {int64_t{viewport} + 1,      int64_t{viewport} + 2,
                                                   int64_t{viewport} * 2 + 1,   int64_t{viewport} * 10 + 3,
                                                   50000,                       1000003,
                                                   INT32_MAX - 1,               INT32_MAX};
            for (const int64_t content : contents)
            {
                if (content <= viewport || content > INT32_MAX)
                {
                    continue;
                }
                const int64_t range = content - viewport;
                const int64_t length = std::max<int64_t>(
                    static_cast<int64_t>(Wide(track) * viewport / content), std::min(32, track));
                const int64_t free_track = track - length;
                std::vector<int64_t> offsets = {0, 1, range / 3, range / 2, range - 1, range};
                for (int index = 0; index < 400; ++index)
                {
                    offsets.push_back(
                        static_cast<int64_t>(random() % static_cast<uint64_t>(range + 1)));
                }
                if (range <= 600)
                {
                    offsets.clear();
                    for (int64_t offset = 0; offset <= range; ++offset)
                    {
                        offsets.push_back(offset);
                    }
                }
                std::sort(offsets.begin(), offsets.end());
                int64_t previous = -1;
                for (const int64_t offset : offsets)
                {
                    ++cases;
                    const UI::ScrollView::Thumb thumb =
                        UI::ScrollView::ThumbFor(track, viewport, static_cast<int32_t>(content),
                                                 static_cast<int32_t>(offset));
                    REQUIRE(thumb.length == length);
                    REQUIRE(thumb.length <= track);
                    REQUIRE(thumb.length >= std::min(32, track));
                    REQUIRE(thumb.position >= 0);
                    REQUIRE(thumb.position + int64_t{thumb.length} <= track);
                    // The nearest whole pixel to the exact position, free * offset / range.
                    const __int128 error = Wide(thumb.position) * range - Wide(free_track) * offset;
                    REQUIRE(error * 2 <= Wide(range));
                    REQUIRE(error * 2 >= -Wide(range));
                    REQUIRE(thumb.position >= previous);
                    previous = thumb.position;
                    if (offset == 0)
                    {
                        REQUIRE(thumb.position == 0);
                    }
                    if (offset == range)
                    {
                        REQUIRE(thumb.position == free_track);
                    }
                }
            }
        }
    }
    CHECK(cases > 20000);
}

TEST_CASE("ui scroll thumb: the minimum length is 32 and never more than the track", "[ui]")
{
    CHECK(UI::ScrollView::ThumbFor(500, 10, 100000, 0).length == 32);
    CHECK(UI::ScrollView::ThumbFor(500, 100, 100000, 0).length == 32);
    CHECK(UI::ScrollView::ThumbFor(500, 1000, 100000, 0).length == 32);
    CHECK(UI::ScrollView::ThumbFor(500, 5000, 100000, 0).length == 32);
    CHECK(UI::ScrollView::ThumbFor(500, 10000, 100000, 0).length == 50);
    CHECK(UI::ScrollView::ThumbFor(20, 10, 100000, 0).length == 20);
    CHECK(UI::ScrollView::ThumbFor(32, 10, 100000, 0).length == 32);
    CHECK(UI::ScrollView::ThumbFor(31, 10, 100000, 0).length == 31);
    CHECK(UI::ScrollView::ThumbFor(1, 0, 5, 3).length == 1);
    CHECK(UI::ScrollView::ThumbFor(0, 10, 100, 5).length == 0);
    // At the minimum, the thumb still reaches both ends.
    CHECK(UI::ScrollView::ThumbFor(500, 10, 100000, 0).position == 0);
    CHECK(UI::ScrollView::ThumbFor(500, 10, 100000, 99990).position == 468);
}

TEST_CASE("ui scroll thumb: dragging maps back to the offset it came from", "[ui]")
{
    std::mt19937 random(5);
    for (int round = 0; round < 3000; ++round)
    {
        const int32_t track = 40 + static_cast<int32_t>(random() % 900);
        const int32_t viewport = 1 + static_cast<int32_t>(random() % 900);
        const int64_t content = viewport + 1 + static_cast<int64_t>(random() % 3000000);
        const int32_t offset = static_cast<int32_t>(random() % (content - viewport + 1));
        const int64_t range = content - viewport;
        const UI::ScrollView::Thumb thumb =
            UI::ScrollView::ThumbFor(track, viewport, static_cast<int32_t>(content), offset);
        const int32_t back = UI::ScrollView::OffsetFor(track, viewport,
                                                       static_cast<int32_t>(content), thumb.position);
        // The offset the thumb's position stands for lands on the same position again, and is
        // within half a pixel's worth of offsets of the first one.
        const UI::ScrollView::Thumb again =
            UI::ScrollView::ThumbFor(track, viewport, static_cast<int32_t>(content), back);
        CHECK(again.position == thumb.position);
        const int64_t free_track = track - thumb.length;
        CHECK(std::abs(int64_t{back} - offset) <= range / free_track / 2 + 1);
    }
    CHECK(UI::ScrollView::OffsetFor(500, 100, 1000, -5) == 0);
    CHECK(UI::ScrollView::OffsetFor(500, 100, 1000, 100000) == 900);
    CHECK(UI::ScrollView::OffsetFor(500, 100, 100, 50) == 0);
    CHECK(UI::ScrollView::OffsetFor(0, 100, 1000, 0) == 0);
    CHECK(UI::ScrollView::OffsetFor(500, 100, INT32_MAX, 100000) <= INT32_MAX - 100);
    CHECK(UI::ScrollView::OffsetFor(500, 100, INT32_MAX, 100000) > 0);
}

TEST_CASE("ui scroll bars show only where their axis overflows", "[ui]")
{
    Rig rig({120, 80});
    SECTION("content that fits")
    {
        rig.UseBlock(110, 79);
        CHECK_FALSE(rig.view->HorizontalBarShown());
        CHECK_FALSE(rig.view->VerticalBarShown());
        CHECK(rig.view->ViewportSize() == UI::Size{120, 80});
        CHECK(rig.view->ContentSize() == UI::Size{120, 80});
    }
    SECTION("exactly the viewport")
    {
        rig.UseBlock(120, 80);
        CHECK_FALSE(rig.view->HorizontalBarShown());
        CHECK_FALSE(rig.view->VerticalBarShown());
    }
    SECTION("taller only")
    {
        rig.UseBlock(100, 300);
        CHECK_FALSE(rig.view->HorizontalBarShown());
        CHECK(rig.view->VerticalBarShown());
        CHECK(rig.view->ViewportSize() == UI::Size{120 - Gutter, 80});
        CHECK(rig.view->ContentSize() == UI::Size{120 - Gutter, 300});
    }
    SECTION("wider only")
    {
        rig.UseBlock(400, 50);
        CHECK(rig.view->HorizontalBarShown());
        CHECK_FALSE(rig.view->VerticalBarShown());
        CHECK(rig.view->ViewportSize() == UI::Size{120, 80 - Gutter});
        CHECK(rig.view->ContentSize() == UI::Size{400, 80 - Gutter});
    }
    SECTION("a gutter makes the other axis overflow: vertical first")
    {
        // 115 wide fits 120, but not the 108 left once the vertical bar takes its 12.
        rig.UseBlock(115, 85);
        CHECK(rig.view->VerticalBarShown());
        CHECK(rig.view->HorizontalBarShown());
        CHECK(rig.view->ViewportSize() == UI::Size{108, 68});
        CHECK(rig.view->ContentSize() == UI::Size{115, 85});
    }
    SECTION("a gutter makes the other axis overflow: horizontal first")
    {
        rig.UseBlock(121, 75);
        CHECK(rig.view->HorizontalBarShown());
        CHECK(rig.view->VerticalBarShown());
        CHECK(rig.view->ViewportSize() == UI::Size{108, 68});
    }
    SECTION("a gutter that is not enough")
    {
        rig.UseBlock(115, 75);
        CHECK_FALSE(rig.view->HorizontalBarShown());
        CHECK_FALSE(rig.view->VerticalBarShown());
    }
    SECTION("one pixel over on each axis")
    {
        rig.UseBlock(121, 81);
        CHECK(rig.view->HorizontalBarShown());
        CHECK(rig.view->VerticalBarShown());
    }
}

TEST_CASE("ui scroll axes can be turned off, and the content then fills the other", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(400, 300);
    rig.view->SetScrollAxes(false, true);
    rig.driver.Settle();
    CHECK_FALSE(rig.view->HorizontalBarShown());
    CHECK(rig.view->VerticalBarShown());
    CHECK(rig.view->ContentSize().width == 120 - Gutter);
    rig.view->SetScrollAxes(true, false);
    rig.driver.Settle();
    CHECK(rig.view->HorizontalBarShown());
    CHECK_FALSE(rig.view->VerticalBarShown());
    CHECK(rig.view->ContentSize().height == 80 - Gutter);
    rig.WheelInside(0, 3);
    CHECK(rig.view->OffsetY() == 0);
    rig.view->SetScrollAxes(false, false);
    rig.driver.Settle();
    CHECK_FALSE(rig.view->HorizontalBarShown());
    CHECK_FALSE(rig.view->VerticalBarShown());
}

TEST_CASE("ui scroll view survives sizes smaller than its gutters", "[ui]")
{
    for (const UI::Size size : {UI::Size{0, 0}, UI::Size{1, 1}, UI::Size{5, 5}, UI::Size{11, 40},
                                UI::Size{12, 12}, UI::Size{13, 13}, UI::Size{24, 3}})
    {
        Rig rig(size);
        rig.UseBlock(500, 500);
        CHECK(rig.view->ViewportSize().width >= 0);
        CHECK(rig.view->ViewportSize().height >= 0);
        rig.WheelInside(1, 1);
        rig.view->ScrollTo(100, 100);
        rig.driver.Settle();
        rig.driver.Press(Origin + 1, Origin + 1);
        rig.driver.Release(Origin + 1, Origin + 1);
        rig.driver.Settle();
        CHECK(rig.view->OffsetX() >= 0);
        CHECK(rig.view->OffsetY() >= 0);
    }
}

TEST_CASE("ui scroll view with no content, then content that comes and goes", "[ui]")
{
    Rig rig({120, 80});
    CHECK(rig.view->Content() == nullptr);
    CHECK_FALSE(rig.view->VerticalBarShown());
    rig.WheelInside(0, 1);
    CHECK(rig.view->OffsetY() == 0);
    Block& block = rig.UseBlock(100, 500);
    CHECK(rig.view->VerticalBarShown());
    CHECK(rig.view->Content() == &block);
    rig.view->ScrollTo(0, 100);
    rig.UseBlock(100, 50);
    CHECK_FALSE(rig.view->VerticalBarShown());
    CHECK(rig.view->OffsetY() == 0);
    rig.UseBlock(100, 500);
    CHECK(rig.view->OffsetY() == 0);
    rig.view->Content()->SetVisible(false);
    rig.driver.Settle();
    CHECK_FALSE(rig.view->VerticalBarShown());
}

TEST_CASE("ui scroll view's preferred size is its measure and nothing else", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(500, 900);
    CHECK(rig.view->Measure(UI::Unbounded) == UI::Size{120, 80});
    CHECK(rig.view->Measure(50) == UI::Size{50, 80});
    CHECK(rig.view->Bounds().width == 120);
    CHECK(rig.view->Bounds().height == 80);
    rig.view->SetPreferredSize({-5, 20});
    CHECK(rig.view->Measure(UI::Unbounded) == UI::Size{0, 20});
}

TEST_CASE("ui scroll wheel moves 48 px a notch, Shift turns it sideways, both clamp", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(400, 600);
    const int32_t max_y = rig.view->ContentSize().height - rig.view->ViewportSize().height;
    const int32_t max_x = rig.view->ContentSize().width - rig.view->ViewportSize().width;
    REQUIRE(max_y == 600 - 68);
    REQUIRE(max_x == 400 - 108);
    rig.WheelInside(0, 1);
    CHECK(rig.view->OffsetY() == 48);
    rig.WheelInside(0, 2);
    CHECK(rig.view->OffsetY() == 144);
    rig.WheelInside(0, -1);
    CHECK(rig.view->OffsetY() == 96);
    rig.WheelInside(1, 0);
    CHECK(rig.view->OffsetX() == 48);
    CHECK(rig.view->OffsetY() == 96);
    rig.WheelInside(1, 1);
    CHECK(rig.view->OffsetX() == 96);
    CHECK(rig.view->OffsetY() == 144);
    rig.WheelInside(0, 1, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.view->OffsetX() == 144);
    CHECK(rig.view->OffsetY() == 144);
    rig.WheelInside(0, -1, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.view->OffsetX() == 96);
    rig.WheelInside(0, 1000);
    CHECK(rig.view->OffsetY() == max_y);
    rig.WheelInside(0, -1000);
    CHECK(rig.view->OffsetY() == 0);
    rig.WheelInside(1000, 0);
    CHECK(rig.view->OffsetX() == max_x);
    rig.WheelInside(-1000, 0);
    CHECK(rig.view->OffsetX() == 0);
    rig.WheelInside(INT32_MAX, INT32_MIN);
    CHECK(rig.view->OffsetX() == max_x);
    CHECK(rig.view->OffsetY() == 0);
}

TEST_CASE("ui scroll wheel over a gutter and over the content both scroll", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(100, 600);
    const Rectangle gutter = rig.VerticalGutter();
    rig.Wheel(gutter.x + 5, gutter.y + 5, 0, 1);
    CHECK(rig.view->OffsetY() == 48);
    rig.Wheel(Origin + 5, Origin + 70, 0, 1);
    CHECK(rig.view->OffsetY() == 96);
}

TEST_CASE("ui scroll wheel that the view cannot use is not taken", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(100, 600);
    const Rectangle bounds = rig.view->Bounds();
    // Whether a widget took the event is what hands it on to the next scroll view.
    const auto scroll = [&](int32_t dx, int32_t dy, uint8_t modifiers = 0)
    {
        UI::PointerEvent event;
        event.kind = UI::PointerKind::Scroll;
        event.position = {bounds.x + 10, bounds.y + 10};
        event.modifiers = modifiers;
        event.scroll_x = dx;
        event.scroll_y = dy;
        return rig.window.GetRoot().DispatchPointer(event);
    };
    CHECK_FALSE(scroll(0, -1));
    CHECK(scroll(0, 1));
    CHECK_FALSE(scroll(1, 0));
    CHECK_FALSE(scroll(0, 1, UI::Mask(UI::Modifier::Shift)));
    rig.view->ScrollTo(0, 100000);
    CHECK_FALSE(scroll(0, 1));
    CHECK(scroll(0, -1));
}

TEST_CASE("ui scroll wheel goes on to the outer scroll view at the inner one's end", "[ui]")
{
    Rig rig({140, 100});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->Add(std::make_unique<Block>(120, 40));
    auto inner = std::make_unique<UI::ScrollView>();
    inner->SetLayout(Start());
    inner->SetPreferredSize({120, 60});
    UI::ScrollView& inner_view = *inner;
    inner_view.SetContent(std::make_unique<Block>(100, 200));
    column->Add(std::move(inner));
    column->Add(std::make_unique<Block>(120, 300));
    rig.Use(std::move(column));
    REQUIRE(rig.view->VerticalBarShown());
    REQUIRE(inner_view.VerticalBarShown());
    const int32_t inner_max = inner_view.ContentSize().height - inner_view.ViewportSize().height;
    REQUIRE(inner_max == 140);
    const int32_t x = Origin + 10;
    const int32_t y = Origin + 40 + 10;
    rig.Wheel(x, y, 0, 1);
    CHECK(inner_view.OffsetY() == 48);
    CHECK(rig.view->OffsetY() == 0);
    rig.Wheel(x, y, 0, 1);
    rig.Wheel(x, y, 0, 1);
    CHECK(inner_view.OffsetY() == inner_max);
    CHECK(rig.view->OffsetY() == 0);
    // At its end, the next notch is the outer view's.
    rig.Wheel(x, y, 0, 1);
    CHECK(inner_view.OffsetY() == inner_max);
    CHECK(rig.view->OffsetY() == 48);
    // The other way round it goes back into the inner one first.
    rig.view->ScrollTo(0, 0);
    rig.Wheel(x, y, 0, -1);
    CHECK(inner_view.OffsetY() == inner_max - 48);
    CHECK(rig.view->OffsetY() == 0);
    // At the inner top, the outer one takes it.
    inner_view.ScrollTo(0, 0);
    rig.view->ScrollTo(0, 100);
    rig.Wheel(x, y - 100 + 80, 0, -1);
    CHECK(inner_view.OffsetY() == 0);
    CHECK(rig.view->OffsetY() == 52);
    // The inner view has no horizontal overflow: a horizontal wheel is not its.
    const int32_t outer_x = rig.view->OffsetX();
    rig.Wheel(x, y - 100 + 80, 0, 1, UI::Mask(UI::Modifier::Shift));
    CHECK(inner_view.OffsetX() == 0);
    CHECK(rig.view->OffsetX() == outer_x);
}

TEST_CASE("ui scroll thumb drag keeps the grab point under the pointer", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(100, 3000);
    const Rectangle gutter = rig.VerticalGutter();
    const UI::ScrollView::Thumb start = rig.VerticalThumb();
    REQUIRE(start.position == 0);
    const int32_t grab = 10;
    const int32_t x = gutter.x + 6;
    rig.driver.Enter(x, gutter.y + start.position + grab);
    rig.driver.Press(x, gutter.y + start.position + grab);
    CHECK(rig.window.GetRoot().Captured() != nullptr);
    for (const int32_t target : {5, 20, 33, 40, 61})
    {
        rig.driver.Move(x, gutter.y + target + grab);
        const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
        const int32_t free_track = rig.view->ViewportSize().height - thumb.length;
        CHECK(thumb.position == std::min(target, free_track));
    }
    // Wandering sideways changes nothing; far past either end clamps.
    rig.driver.Move(x + 300, gutter.y + 10 + grab);
    CHECK(rig.VerticalThumb().position == 10);
    rig.driver.Move(x - 100, gutter.y + 5000);
    const UI::ScrollView::Thumb end = rig.VerticalThumb();
    CHECK(end.position == rig.view->ViewportSize().height - end.length);
    CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    rig.driver.Move(x, gutter.y - 5000);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Move(x, gutter.y + 30 + grab);
    const int32_t dragged = rig.view->OffsetY();
    rig.driver.Release(x, gutter.y + 30 + grab);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
    rig.driver.Move(x, gutter.y + 70);
    CHECK(rig.view->OffsetY() == dragged);
}

TEST_CASE("ui scroll thumb drag on the horizontal bar", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(3000, 60);
    const Rectangle gutter = rig.HorizontalGutter();
    const UI::ScrollView::Thumb start = rig.HorizontalThumb();
    const int32_t y = gutter.y + 6;
    rig.driver.Enter(gutter.x + 3, y);
    rig.driver.Press(gutter.x + start.position + 4, y);
    rig.driver.Move(gutter.x + 50, y);
    CHECK(rig.HorizontalThumb().position == 46);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Release(gutter.x + 50, y);
}

TEST_CASE("ui scroll drag ends with the last button, a lost focus or a removal", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(100, 3000);
    const Rectangle gutter = rig.VerticalGutter();
    const int32_t x = gutter.x + 6;
    rig.driver.KeyFocus(true);
    rig.driver.Enter(x, gutter.y + 5);
    rig.driver.Press(x, gutter.y + 5);
    rig.driver.Move(x, gutter.y + 25);
    const int32_t moved = rig.view->OffsetY();
    CHECK(moved > 0);
    rig.driver.KeyFocus(false);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
    rig.driver.Move(x, gutter.y + 60);
    CHECK(rig.view->OffsetY() == moved);
    rig.driver.Release(x, gutter.y + 60);
    rig.driver.KeyFocus(true);

    rig.driver.Press(x, gutter.y + rig.VerticalThumb().position + 2);
    CHECK(rig.window.GetRoot().Captured() != nullptr);
    UI::Widget* content = rig.window.GetRoot().Content();
    std::unique_ptr<UI::Widget> removed = content->Remove(*rig.view);
    rig.driver.Move(x, gutter.y + 40);
    rig.driver.Release(x, gutter.y + 40);
    rig.driver.Settle();
    CHECK(rig.window.GetRoot().Captured() == nullptr);
}

TEST_CASE("ui scroll a click in the gutter pages towards it", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(300, 3000);
    const int32_t page_y = rig.view->ViewportSize().height * 9 / 10;
    const int32_t page_x = rig.view->ViewportSize().width * 9 / 10;
    Rectangle gutter = rig.VerticalGutter();
    const int32_t x = gutter.x + 6;
    rig.driver.Click(x, gutter.y + gutter.height - 3);
    CHECK(rig.view->OffsetY() == page_y);
    rig.driver.Click(x, gutter.y + gutter.height - 3);
    CHECK(rig.view->OffsetY() == 2 * page_y);
    // Above the thumb: a page back.
    const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
    REQUIRE(thumb.position > 2);
    rig.driver.Click(x, gutter.y + thumb.position / 2);
    CHECK(rig.view->OffsetY() == page_y);
    // On the thumb: nothing.
    const UI::ScrollView::Thumb now = rig.VerticalThumb();
    rig.driver.Click(x, gutter.y + now.position + now.length / 2);
    CHECK(rig.view->OffsetY() == page_y);
    // The horizontal bar pages sideways.
    rig.view->ScrollTo(0, 0);
    gutter = rig.HorizontalGutter();
    rig.driver.Click(gutter.x + gutter.width - 3, gutter.y + 6);
    CHECK(rig.view->OffsetX() == page_x);
    CHECK(rig.view->OffsetY() == 0);
    // The right button does nothing.
    UI::HostEvent press =
        Driver::Pointer(UI::HostEventKind::PointerButton, gutter.x + gutter.width - 3, gutter.y + 6);
    press.button = UI::Button::Right;
    press.pressed = true;
    rig.driver.Send(press);
    press.pressed = false;
    rig.driver.Send(press);
    CHECK(rig.view->OffsetX() == page_x);
}

TEST_CASE("ui scroll keys from a focusable view", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(400, 3000);
    rig.view->SetFocusable(true);
    REQUIRE(rig.window.SetFocus(rig.view, UI::FocusSource::Keyboard));
    const int32_t page = rig.view->ViewportSize().height * 9 / 10;
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->OffsetY() == 24);
    rig.driver.Tap(KeyDown, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.view->OffsetY() == 48);
    rig.driver.Tap(KeyUp);
    CHECK(rig.view->OffsetY() == 24);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyUp);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->OffsetY() == page);
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->OffsetY() == 2 * page);
    rig.driver.Tap(KeyPageUp);
    CHECK(rig.view->OffsetY() == page);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    rig.driver.Tap(KeyHome);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Tap(KeyRight);
    CHECK(rig.view->OffsetX() == 24);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.view->OffsetX() == 0);
    // A held key repeats.
    rig.driver.Key(KeyDown, UI::KeyAction::Press);
    rig.driver.Key(KeyDown, UI::KeyAction::Repeat);
    rig.driver.Key(KeyDown, UI::KeyAction::Repeat);
    rig.driver.Key(KeyDown, UI::KeyAction::Release);
    CHECK(rig.view->OffsetY() == 72);
    // Control, Alt and Super make it something else.
    rig.driver.Tap(KeyDown, UI::Mask(UI::Modifier::Control));
    rig.driver.Tap(KeyEnd, UI::Mask(UI::Modifier::Alt));
    rig.driver.Tap(KeyPageDown, UI::Mask(UI::Modifier::Super));
    CHECK(rig.view->OffsetY() == 72);
}

TEST_CASE("ui scroll keys leave an axis with no overflow to others", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(400, 60);
    rig.view->SetFocusable(true);
    REQUIRE(rig.window.SetFocus(rig.view, UI::FocusSource::Keyboard));
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Tap(KeyRight);
    CHECK(rig.view->OffsetX() == 24);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.view->OffsetX() == rig.view->ContentSize().width - rig.view->ViewportSize().width);
    rig.driver.Tap(KeyHome);
    CHECK(rig.view->OffsetX() == 0);
}

TEST_CASE("ui scroll a focused button's keys scroll the view", "[ui]")
{
    Rig rig({120, 100});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(4);
    for (int index = 0; index < 12; ++index)
    {
        column->Add(std::make_unique<UI::PushButton>("Button " + std::to_string(index)));
    }
    rig.Use(std::move(column));
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() != nullptr);
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->OffsetY() == 24);
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->OffsetY() == 24 + 90);
    CHECK(rig.window.Focus() != nullptr);
}

TEST_CASE("ui scroll keeps a keyboard-focused descendant visible", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(4);
    std::vector<UI::PushButton*> buttons;
    for (int index = 0; index < 12; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("Button " + std::to_string(index));
        buttons.push_back(button.get());
        column->Add(std::move(button));
    }
    rig.Use(std::move(column));
    REQUIRE(rig.view->VerticalBarShown());
    // The pitch is 30: button n lies at y = 30 n, 26 high; the ring adds 3 on each side.
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == buttons[0]);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == buttons[2]);
    CHECK(rig.view->OffsetY() == 60 + 26 + 3 - 80);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.view->OffsetY() == 90 + 26 + 3 - 80);
    // Going back up scrolls only as far as the ring.
    rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.window.Focus() == buttons[1]);
    CHECK(rig.view->OffsetY() == 30 - 3);
    rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.window.Focus() == buttons[0]);
    CHECK(rig.view->OffsetY() == 0);
    // Wrapping from the first goes to the last, and from the last to the first.
    rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.window.Focus() == buttons[11]);
    CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.view->OffsetY() == 0);
}

TEST_CASE("ui scroll: a click's focus does not scroll, a program's does", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(4);
    std::vector<UI::PushButton*> buttons;
    for (int index = 0; index < 6; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("Button " + std::to_string(index));
        buttons.push_back(button.get());
        column->Add(std::move(button));
    }
    rig.Use(std::move(column));
    // Button 2 at y 60..86 is cut by the viewport's end at 80.
    rig.driver.Click(Origin + 30, Origin + 70);
    CHECK(rig.window.Focus() == buttons[2]);
    CHECK(rig.view->OffsetY() == 0);
    REQUIRE(rig.window.SetFocus(buttons[4], UI::FocusSource::Pointer));
    CHECK(rig.view->OffsetY() == 0);
    REQUIRE(rig.window.SetFocus(buttons[5], UI::FocusSource::Program));
    CHECK(rig.view->OffsetY() > 0);
}

TEST_CASE("ui scroll reveals sideways", "[ui]")
{
    Rig rig({120, 80});
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    row->SetSpacing(6);
    std::vector<UI::PushButton*> buttons;
    for (int index = 0; index < 8; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("Item " + std::to_string(index));
        buttons.push_back(button.get());
        row->Add(std::move(button));
    }
    rig.Use(std::move(row));
    REQUIRE(rig.view->HorizontalBarShown());
    REQUIRE_FALSE(rig.view->VerticalBarShown());
    for (int index = 0; index < 8; ++index)
    {
        rig.driver.Tap(UI::KeyTab);
        const UI::Rectangle bounds = buttons[static_cast<size_t>(index)]->Bounds();
        const int32_t left = bounds.x - rig.view->OffsetX();
        CHECK(left >= 0);
        CHECK(left + bounds.width <= rig.view->ViewportSize().width);
        if (index > 0 && index < 7)
        {
            CHECK(left >= 3);
            CHECK(left + bounds.width + 3 <= rig.view->ViewportSize().width);
        }
    }
    CHECK(rig.view->OffsetX() == rig.view->ContentSize().width - rig.view->ViewportSize().width);
}

TEST_CASE("ui scroll: nested views both scroll to a focused button", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->Add(std::make_unique<Block>(100, 100));
    auto inner = std::make_unique<UI::ScrollView>();
    inner->SetLayout(Start());
    inner->SetPreferredSize({100, 60});
    UI::ScrollView& inner_view = *inner;
    auto buttons_box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    buttons_box->SetSpacing(4);
    std::vector<UI::PushButton*> buttons;
    for (int index = 0; index < 10; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("Button " + std::to_string(index));
        buttons.push_back(button.get());
        buttons_box->Add(std::move(button));
    }
    inner_view.SetContent(std::move(buttons_box));
    column->Add(std::move(inner));
    rig.Use(std::move(column));
    REQUIRE(inner_view.VerticalBarShown());
    REQUIRE(rig.window.SetFocus(buttons[7], UI::FocusSource::Keyboard));
    // Inner: the button at 210..236 plus the ring ends at 239; the viewport is 60 high.
    CHECK(inner_view.OffsetY() == 239 - 60);
    // Outer: the inner view starts at 100 and its viewport ends 60 below.
    CHECK(rig.view->OffsetY() == 100 + 60 - 80);
}

TEST_CASE("ui scroll: a child larger than the viewport shows its start", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->Add(std::make_unique<Block>(100, 200));
    auto tall = std::make_unique<FocusBlock>(100, 300);
    FocusBlock& tall_block = *tall;
    column->Add(std::move(tall));
    column->Add(std::make_unique<Block>(100, 400));
    rig.Use(std::move(column));
    // Off screen below: its top, and the ring above it.
    REQUIRE(rig.window.SetFocus(&tall_block, UI::FocusSource::Keyboard));
    CHECK(rig.view->OffsetY() == 200 - 3);
    // Partly visible: nothing moves.
    rig.window.SetFocus(nullptr);
    rig.view->ScrollTo(0, 350);
    REQUIRE(rig.window.SetFocus(&tall_block, UI::FocusSource::Keyboard));
    CHECK(rig.view->OffsetY() == 350);
    // Off screen above.
    rig.window.SetFocus(nullptr);
    rig.view->ScrollTo(0, 700);
    REQUIRE(rig.window.SetFocus(&tall_block, UI::FocusSource::Keyboard));
    CHECK(rig.view->OffsetY() == 197);
}

TEST_CASE("ui scroll reveal takes an area in the asking widget's coordinates", "[ui]")
{
    Rig rig({120, 100});
    Block& block = rig.UseBlock(100, 1000);
    block.Reveal({0, 500, 10, 10});
    CHECK(rig.view->OffsetY() == 510 - 100);
    block.Reveal({0, 520, 10, 10});
    CHECK(rig.view->OffsetY() == 520 + 10 - 100);
    block.Reveal({0, 300, 10, 10});
    CHECK(rig.view->OffsetY() == 300);
    block.Reveal({0, 305, 10, 10});
    CHECK(rig.view->OffsetY() == 300);
    block.Reveal({0, 5000, 10, 10});
    CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    block.Reveal({0, -50, 10, 10});
    CHECK(rig.view->OffsetY() == 0);
    // An empty area is a point.
    block.Reveal({0, 400, 0, 0});
    CHECK(rig.view->OffsetY() == 300);
    // A widget outside any scroll view asks nobody.
    UI::Box loose(UI::Box::Direction::Column);
    loose.Reveal({0, 0, 1, 1});
}

TEST_CASE("ui scroll: content that changes size keeps the offset clamped", "[ui]")
{
    Rig rig({120, 80});
    Block& block = rig.UseBlock(100, 300);
    rig.view->ScrollTo(0, 100000);
    CHECK(rig.view->OffsetY() == 300 - 80);
    block.SetSize({100, 150});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 150 - 80);
    block.SetSize({100, 60});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 0);
    CHECK_FALSE(rig.view->VerticalBarShown());
    block.SetSize({100, 1000});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 0);
    rig.view->ScrollTo(0, 500);
    block.SetSize({100, 1200});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 500);
    // The viewport changes: a taller one clamps, one that holds everything resets.
    rig.view->SetPreferredSize({120, 400});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 500);
    rig.view->ScrollTo(0, 100000);
    CHECK(rig.view->OffsetY() == 800);
    rig.view->SetPreferredSize({120, 1000});
    rig.driver.Settle();
    CHECK(rig.view->VerticalBarShown());
    CHECK(rig.view->OffsetY() == 200);
    rig.view->SetPreferredSize({120, 1300});
    rig.driver.Settle();
    CHECK_FALSE(rig.view->VerticalBarShown());
    CHECK(rig.view->OffsetY() == 0);
    rig.view->SetPreferredSize({120, 80});
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == 0);
    // Sideways too.
    block.SetSize({900, 1200});
    rig.driver.Settle();
    rig.view->ScrollTo(100000, 0);
    CHECK(rig.view->OffsetX() == 900 - 108);
    block.SetSize({200, 1200});
    rig.driver.Settle();
    CHECK(rig.view->OffsetX() == 200 - 108);
}

TEST_CASE("ui scroll handles content sizes near the 32-bit limit", "[ui]")
{
    Rig rig({120, 80});
    Block& block = rig.UseBlock(INT32_MAX, INT32_MAX);
    REQUIRE(rig.view->HorizontalBarShown());
    REQUIRE(rig.view->VerticalBarShown());
    const int32_t max_x = INT32_MAX - rig.view->ViewportSize().width;
    const int32_t max_y = INT32_MAX - rig.view->ViewportSize().height;
    rig.view->ScrollTo(INT32_MAX, INT32_MAX);
    rig.driver.Settle();
    CHECK(rig.view->OffsetX() == max_x);
    CHECK(rig.view->OffsetY() == max_y);
    CHECK(rig.VerticalThumb().length == 32);
    CHECK(rig.VerticalThumb().position == rig.view->ViewportSize().height - 32);
    // The content's last cells are painted over the whole viewport.
    const Rectangle bounds = rig.view->Bounds();
    for (int32_t y = 0; y < rig.view->ViewportSize().height; y += 5)
    {
        CHECK(rig.Pixel(bounds.x + 2, bounds.y + y) != rig.Surface());
    }
    rig.WheelInside(0, 1);
    CHECK(rig.view->OffsetY() == max_y);
    rig.WheelInside(0, -1);
    CHECK(rig.view->OffsetY() == max_y - 48);
    rig.WheelInside(0, 100000000);
    CHECK(rig.view->OffsetY() == max_y);
    block.SetSize({INT32_MAX, 100});
    rig.driver.Settle();
    block.SetSize({100, INT32_MAX});
    rig.driver.Settle();
    // A drag across the whole track reaches both ends.
    const Rectangle gutter = rig.VerticalGutter();
    rig.driver.Enter(gutter.x + 6, gutter.y + 4);
    rig.driver.Press(gutter.x + 6, gutter.y + 4);
    rig.driver.Move(gutter.x + 6, gutter.y + 5000);
    CHECK(rig.view->OffsetY() == INT32_MAX - rig.view->ViewportSize().height);
    rig.driver.Move(gutter.x + 6, gutter.y - 5000);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Release(gutter.x + 6, gutter.y);
}

TEST_CASE("ui scroll: events and hits go to content only inside the viewport", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(4);
    int activated = 0;
    std::vector<UI::PushButton*> buttons;
    for (int index = 0; index < 8; ++index)
    {
        auto button = std::make_unique<UI::PushButton>("B" + std::to_string(index));
        button->SetOnActivated([&activated] { ++activated; });
        buttons.push_back(button.get());
        column->Add(std::move(button));
    }
    rig.Use(std::move(column));
    UI::Root& root = rig.window.GetRoot();
    const Rectangle gutter = rig.VerticalGutter();
    // In the gutter: a bar, never the content.
    for (int32_t y = 0; y < 80; y += 9)
    {
        const UI::Widget* hit = root.HitTest({gutter.x + 6, gutter.y + y});
        REQUIRE(hit != nullptr);
        CHECK_FALSE(hit->Within(*rig.view->Content()));
    }
    // Just outside the view: nothing of the view.
    for (const UI::Point point :
         {UI::Point{Origin + 10, Origin + 80}, UI::Point{Origin + 10, Origin + 81},
          UI::Point{Origin + 120, Origin + 10}, UI::Point{Origin - 1, Origin + 10},
          UI::Point{Origin + 10, Origin - 1}})
    {
        const UI::Widget* hit = root.HitTest(point);
        REQUIRE(hit != nullptr);
        CHECK_FALSE(hit->Within(*rig.view));
    }
    CHECK(root.HitTest({Origin + 20, Origin + 10}) == buttons[0]);
    // A button cut by the viewport's bottom edge takes a press on its visible part only.
    CHECK(root.HitTest({Origin + 20, Origin + 79}) == buttons[2]);
    CHECK(root.HitTest({Origin + 20, Origin + 80}) != buttons[2]);
    rig.driver.Click(Origin + 20, Origin + 80);
    CHECK(activated == 0);
    rig.driver.Click(Origin + 20, Origin + 79);
    CHECK(activated == 1);
    // A click in the gutter at a button's height reaches nothing.
    rig.driver.Click(gutter.x + 6, gutter.y + 10);
    CHECK(activated == 1);
    // Scrolled, the buttons move.
    rig.view->ScrollTo(0, 45);
    rig.driver.Settle();
    CHECK(root.HitTest({Origin + 20, Origin + 10}) == buttons[1]);
    CHECK(root.HitTest({Origin + 20, Origin + 1}) == buttons[1]);
}

TEST_CASE("ui scroll: a row's grown hit area does not leak out of the viewport", "[ui]")
{
    Rig rig({120, 80});
    UI::CheckBox probe("Check");
    const int32_t height = probe.Measure(UI::Unbounded).height;
    REQUIRE(height < 24);
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    // The row ends at 79, its hit area grows past the viewport's end at 80.
    column->Add(std::make_unique<Block>(100, 79 - height));
    column->Add(std::make_unique<UI::CheckBox>("Check"));
    rig.Use(std::move(column));
    UI::Root& root = rig.window.GetRoot();
    UI::Widget* check = rig.view->Content()->ChildAt(1);
    REQUIRE(check != nullptr);
    REQUIRE(check->Bounds().y + check->Bounds().height == 79);
    REQUIRE(check->HitBounds().y + check->HitBounds().height > 80);
    CHECK(root.HitTest({Origin + 5, Origin + 79}) == check);
    const UI::Widget* below = root.HitTest({Origin + 5, Origin + 80});
    REQUIRE(below != nullptr);
    CHECK(below != check);
    CHECK_FALSE(below->Within(*rig.view));
}

TEST_CASE("ui scroll thumbs look as the design says", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(100, 3000);
    const UI::Theme& theme = rig.theme;
    const Rectangle gutter = rig.VerticalGutter();
    const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
    REQUIRE(thumb.position == 0);
    const int32_t mid = gutter.y + thumb.length / 2;
    const uint32_t text = Rgb(theme.text);
    const uint32_t surface = rig.Surface();
    // Resting: 6 wide, centred, `text` at 30%, no track.
    CHECK(rig.Pixel(gutter.x + 2, mid) == surface);
    ExpectBlend(rig.Pixel(gutter.x + 3, mid), text, surface, 77);
    ExpectBlend(rig.Pixel(gutter.x + 8, mid), text, surface, 77);
    CHECK(rig.Pixel(gutter.x + 9, mid) == surface);
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + thumb.length + 1) == surface);
    // The prototype's thumb has a transparent border: the pill stops 3 px short of both ends.
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + thumb.length - 1) == surface);
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + thumb.length - 3) == surface);
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + thumb.length - 4) != surface);
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + 2) == surface);
    CHECK(rig.Pixel(gutter.x + 6, gutter.y + 3) != surface);
    // Hovered: 8 wide, 48%.
    rig.driver.Enter(gutter.x + 6, mid);
    rig.driver.Move(gutter.x + 6, mid);
    rig.driver.Settle();
    CHECK(rig.Pixel(gutter.x + 1, mid) == surface);
    ExpectBlend(rig.Pixel(gutter.x + 2, mid), text, surface, 122);
    ExpectBlend(rig.Pixel(gutter.x + 9, mid), text, surface, 122);
    CHECK(rig.Pixel(gutter.x + 10, mid) == surface);
    // On the gutter but off the thumb: still resting.
    rig.driver.Move(gutter.x + 6, gutter.y + gutter.height - 3);
    rig.driver.Settle();
    ExpectBlend(rig.Pixel(gutter.x + 3, mid), text, surface, 77);
    CHECK(rig.Pixel(gutter.x + 2, mid) == surface);
    // Pressed on the thumb: `accent`, 8 wide.
    rig.driver.Move(gutter.x + 6, mid);
    rig.driver.Press(gutter.x + 6, mid);
    rig.driver.Settle();
    CHECK(rig.Pixel(gutter.x + 1, mid) == surface);
    CHECK(rig.Pixel(gutter.x + 2, mid) == Rgb(theme.accent));
    CHECK(rig.Pixel(gutter.x + 9, mid) == Rgb(theme.accent));
    CHECK(rig.Pixel(gutter.x + 10, mid) == surface);
    rig.driver.Release(gutter.x + 6, mid);
    rig.driver.Settle();
    ExpectBlend(rig.Pixel(gutter.x + 2, mid), text, surface, 122);
    rig.driver.Leave();
    rig.driver.Settle();
    ExpectBlend(rig.Pixel(gutter.x + 3, mid), text, surface, 77);
}

TEST_CASE("ui scroll the thumb stays hovered when the wheel moves it under the pointer", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(100, 3000);
    const Rectangle gutter = rig.VerticalGutter();
    const uint32_t text = Rgb(rig.theme.text);
    const uint32_t surface = rig.Surface();
    // The pointer rests below the thumb's first place; the wheel then slides the thumb to it.
    rig.driver.Enter(gutter.x + 6, gutter.y + 40);
    rig.driver.Move(gutter.x + 6, gutter.y + 40);
    ExpectBlend(rig.Pixel(gutter.x + 3, gutter.y + 16), text, surface, 77);
    rig.Wheel(gutter.x + 6, gutter.y + 40, 0, 20);
    rig.driver.Settle();
    const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
    REQUIRE(thumb.position <= 40);
    REQUIRE(thumb.position + thumb.length > 40);
    ExpectBlend(rig.Pixel(gutter.x + 2, gutter.y + 40), text, surface, 122);
}

TEST_CASE("ui scroll corner stays empty where both bars show", "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        Rig rig({120, 100}, id);
        rig.UseBlock(400, 400);
        const Rectangle bounds = rig.view->Bounds();
        for (int32_t dy = 0; dy < Gutter; ++dy)
        {
            for (int32_t dx = 0; dx < Gutter; ++dx)
            {
                CHECK(rig.Pixel(bounds.x + bounds.width - Gutter + dx,
                                bounds.y + bounds.height - Gutter + dy) == rig.Surface());
            }
        }
    }
}

TEST_CASE("ui scroll high contrast: a solid 8 px thumb on a sunken track", "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::ContrastDark, UI::ThemeId::ContrastLight})
    {
        Rig rig({120, 100}, id);
        rig.UseBlock(100, 3000);
        const UI::Theme& theme = rig.theme;
        const Rectangle gutter = rig.VerticalGutter();
        const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
        const int32_t mid = gutter.y + thumb.position + thumb.length / 2;
        const int32_t below = gutter.y + thumb.position + thumb.length + 5;
        // The track fills the gutter's width; the thumb is 8 wide whatever the state.
        for (int state = 0; state < 3; ++state)
        {
            if (state == 1)
            {
                rig.driver.Enter(gutter.x + 6, mid);
                rig.driver.Move(gutter.x + 6, mid);
            }
            if (state == 2)
            {
                rig.driver.Press(gutter.x + 6, mid);
            }
            rig.driver.Settle();
            CHECK(rig.Pixel(gutter.x, mid) == Rgb(theme.sunken));
            CHECK(rig.Pixel(gutter.x + 1, mid) == Rgb(theme.sunken));
            CHECK(rig.Pixel(gutter.x + 2, mid) == Rgb(theme.text));
            CHECK(rig.Pixel(gutter.x + 9, mid) == Rgb(theme.text));
            CHECK(rig.Pixel(gutter.x + 10, mid) == Rgb(theme.sunken));
            CHECK(rig.Pixel(gutter.x + 11, mid) == Rgb(theme.sunken));
            CHECK(rig.Pixel(gutter.x + 6, below) == Rgb(theme.sunken));
        }
        rig.driver.Release(gutter.x + 6, mid);
    }
}

TEST_CASE("ui scroll horizontal bar mirrors the vertical one", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(3000, 60);
    const Rectangle gutter = rig.HorizontalGutter();
    const UI::ScrollView::Thumb thumb = rig.HorizontalThumb();
    const int32_t mid = gutter.x + thumb.position + thumb.length / 2;
    const uint32_t text = Rgb(rig.theme.text);
    CHECK(rig.Pixel(mid, gutter.y + 2) == rig.Surface());
    ExpectBlend(rig.Pixel(mid, gutter.y + 3), text, rig.Surface(), 77);
    ExpectBlend(rig.Pixel(mid, gutter.y + 8), text, rig.Surface(), 77);
    CHECK(rig.Pixel(mid, gutter.y + 9) == rig.Surface());
}

TEST_CASE("ui scroll: the content is clipped to the viewport and nothing leaks", "[ui]")
{
    // Two rigs that differ only in the content painting: outside the viewport they must agree.
    std::mt19937 random(31);
    for (const UI::Size content : {UI::Size{300, 500}, UI::Size{400, 50}, UI::Size{100, 900},
                                   UI::Size{115, 85}, UI::Size{100, 40}})
    {
        Rig painted({120, 80});
        Rig bare({120, 80});
        painted.UseBlock(content.width, content.height, true);
        bare.UseBlock(content.width, content.height, false);
        for (int round = 0; round < 12; ++round)
        {
            const int32_t x = static_cast<int32_t>(random() % 400);
            const int32_t y = static_cast<int32_t>(random() % 900);
            painted.view->ScrollTo(x, y);
            bare.view->ScrollTo(x, y);
            painted.driver.Settle();
            bare.driver.Settle();
            const std::vector<uint32_t> with = painted.driver.Pixels();
            const std::vector<uint32_t> without = bare.driver.Pixels();
            const UI::Size viewport = painted.view->ViewportSize();
            const Rectangle view_rect = painted.ViewRect();
            bool differs_inside = false;
            for (int32_t py = 0; py < 160; ++py)
            {
                for (int32_t px = 0; px < 200; ++px)
                {
                    const size_t index = static_cast<size_t>(py) * 200 + static_cast<size_t>(px);
                    const bool inside = px >= view_rect.x && px < view_rect.x + viewport.width &&
                                        py >= view_rect.y && py < view_rect.y + viewport.height;
                    if (inside)
                    {
                        differs_inside = differs_inside || with[index] != without[index];
                    }
                    else
                    {
                        REQUIRE(with[index] == without[index]);
                    }
                }
            }
            CHECK(differs_inside);
        }
    }
}

TEST_CASE("ui scroll damage repaint equals a full repaint after any scrolling", "[ui]")
{
    std::mt19937 random(17);
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        Rig rig({120, 80}, id);
        Block& block = rig.UseBlock(500, 700);
        for (int round = 0; round < 120; ++round)
        {
            switch (random() % 6)
            {
            case 0:
                rig.view->ScrollTo(static_cast<int32_t>(random() % 500),
                                   static_cast<int32_t>(random() % 700));
                break;
            case 1:
                rig.WheelInside(static_cast<int32_t>(random() % 5) - 2,
                                static_cast<int32_t>(random() % 7) - 3,
                                (random() % 3) == 0 ? UI::Mask(UI::Modifier::Shift) : 0);
                break;
            case 2:
            {
                const Rectangle gutter = rig.VerticalGutter();
                rig.driver.Enter(gutter.x + 6, gutter.y + 3);
                rig.driver.Press(gutter.x + 6, gutter.y + 3);
                rig.driver.Move(gutter.x + 6, gutter.y + static_cast<int32_t>(random() % 90));
                rig.driver.Release(gutter.x + 6, gutter.y + 30);
                break;
            }
            case 3:
                block.Invalidate({static_cast<int32_t>(random() % 300),
                                  static_cast<int32_t>(random() % 300),
                                  static_cast<int32_t>(random() % 200),
                                  static_cast<int32_t>(random() % 200)});
                break;
            case 4:
                block.SetSize({300 + static_cast<int32_t>(random() % 400),
                               400 + static_cast<int32_t>(random() % 500)});
                break;
            default:
                rig.driver.Move(Origin + static_cast<int32_t>(random() % 150),
                                Origin + static_cast<int32_t>(random() % 100));
                break;
            }
            rig.driver.Settle();
            const std::vector<uint32_t> damaged = rig.driver.Pixels();
            rig.window.GetRoot().InvalidateAll();
            rig.driver.Settle();
            REQUIRE(rig.driver.Pixels() == damaged);
        }
    }
}

TEST_CASE("ui scroll: scrolling damages the viewport and the bars, nothing outside", "[ui]")
{
    Rig rig({120, 80});
    rig.UseBlock(500, 700);
    UI::Root& root = rig.window.GetRoot();
    rig.driver.Settle();
    REQUIRE_FALSE(root.HasDamage());
    const Rectangle bounds = rig.ViewRect();
    for (const int32_t y : {1, 37, 500})
    {
        rig.view->ScrollTo(0, y);
        REQUIRE(root.HasDamage());
        const Graphics::Region& damage = root.Damage();
        const Rectangle box = damage.Bounds();
        CHECK(box.x >= bounds.x);
        CHECK(box.y >= bounds.y);
        CHECK(box.x + box.width <= bounds.x + bounds.width);
        CHECK(box.y + box.height <= bounds.y + bounds.height);
        const UI::Size viewport = rig.view->ViewportSize();
        CHECK(damage.Contains(bounds.x, bounds.y));
        CHECK(damage.Contains(bounds.x + viewport.width - 1, bounds.y + viewport.height - 1));
        CHECK(damage.Contains(bounds.x + viewport.width / 2, bounds.y + viewport.height / 2));
        rig.driver.Settle();
    }
    // No change, no damage.
    rig.view->ScrollTo(0, 500);
    rig.driver.Settle();
    rig.view->ScrollTo(0, 500);
    CHECK_FALSE(root.HasDamage());
}

TEST_CASE("ui scroll disabled view takes no wheel and draws its thumb faded", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(100, 3000);
    const Rectangle gutter = rig.VerticalGutter();
    const UI::ScrollView::Thumb thumb = rig.VerticalThumb();
    const int32_t mid = gutter.y + thumb.position + thumb.length / 2;
    const uint32_t enabled = rig.Pixel(gutter.x + 5, mid);
    rig.view->SetEnabled(false);
    rig.driver.Settle();
    const uint32_t faded = rig.Pixel(gutter.x + 5, mid);
    CHECK(faded != enabled);
    // Nearer the surface than the enabled thumb is.
    const auto distance = [&](uint32_t pixel)
    {
        int32_t sum = 0;
        for (const int shift : {0, 8, 16})
        {
            sum += std::abs(Channel(pixel, shift) - Channel(rig.Surface(), shift));
        }
        return sum;
    };
    CHECK(distance(faded) < distance(enabled));
    rig.WheelInside(0, 1);
    CHECK(rig.view->OffsetY() == 0);
    rig.driver.Click(gutter.x + 6, gutter.y + gutter.height - 3);
    CHECK(rig.view->OffsetY() == 0);
    rig.view->SetEnabled(true);
    rig.WheelInside(0, 1);
    CHECK(rig.view->OffsetY() == 48);
}

TEST_CASE("ui scroll view is not a Tab stop unless asked, and its bars never are", "[ui]")
{
    Rig rig({120, 100});
    rig.UseBlock(400, 3000);
    CHECK(rig.view->GetRole() == UI::Role::ScrollView);
    CHECK_FALSE(rig.view->Focusable());
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == nullptr);
    rig.view->SetFocusable(true);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == rig.view);
    CHECK(rig.window.FocusRingShown());
    rig.view->SetFocusable(false);
    rig.driver.Settle();
    CHECK(rig.window.Focus() == nullptr);
    // A click in the gutter focuses a focusable view without the ring.
    rig.view->SetFocusable(true);
    const Rectangle gutter = rig.VerticalGutter();
    rig.driver.Click(gutter.x + 6, gutter.y + gutter.height - 3);
    CHECK(rig.window.Focus() == rig.view);
    CHECK_FALSE(rig.window.FocusRingShown());
}

TEST_CASE("ui scroll: replacing the content with a focused widget in it moves the focus on", "[ui]")
{
    Rig rig({120, 80});
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->Add(std::make_unique<UI::PushButton>("One"));
    rig.Use(std::move(column));
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() != nullptr);
    rig.UseBlock(100, 500);
    CHECK(rig.window.Focus() == nullptr);
    CHECK(rig.view->VerticalBarShown());
}

namespace
{

class TabRig
{
public:
    explicit TabRig(UI::ThemeId id = UI::ThemeId::Dusk, UI::Size size = {300, 80})
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        auto bar = std::make_unique<UI::TabBar>();
        tabs = bar.get();
        column->Add(std::move(bar));
        window.GetRoot().SetContent(std::move(column));
    }

    void Fill(std::initializer_list<const char*> names = {"General", "Sharing", "Details"})
    {
        for (const char* name : names)
        {
            tabs->AddTab(name);
        }
        driver.Settle();
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    uint32_t Surface() const
    {
        return Rgb(theme.surface);
    }

    // The tab's rectangle in window coordinates.
    Rectangle Tab(size_t index) const
    {
        const Rectangle bounds = tabs->Bounds();
        const Rectangle tab = tabs->TabRectangle(index);
        return {bounds.x + tab.x, bounds.y + tab.y, tab.width, tab.height};
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::TabBar* tabs = nullptr;
};

bool HasColor(const TabRig& rig, const Rectangle& area, uint32_t color)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (rig.Pixel(x, y) == color)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("ui tabs size: a text line plus 16, tabs padded 10 and 2 apart", "[ui]")
{
    TabRig rig;
    rig.Fill();
    const int32_t line = UI::FontOf(UI::TypeRole::Body).LineHeight();
    const Rectangle bounds = rig.tabs->Bounds();
    CHECK(bounds.height == line + 16);
    int32_t expected = 0;
    for (size_t index = 0; index < 3; ++index)
    {
        const Rectangle tab = rig.tabs->TabRectangle(index);
        CHECK(tab.x == expected);
        CHECK(tab.width ==
              20 + UI::FontOf(UI::TypeRole::Body).MeasureText(rig.tabs->TabText(index).c_str()));
        expected = tab.x + tab.width + 2;
    }
    CHECK(rig.tabs->Measure(UI::Unbounded).width == expected - 2);
    CHECK(rig.tabs->Measure(50).width == 50);
    CHECK(rig.tabs->Measure(UI::Unbounded).height == line + 16);
    CHECK(rig.tabs->TabRectangle(3).width == 0);
}

TEST_CASE("ui tabs look: a line across, an accent underline over it, muted and text", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        TabRig rig(static_cast<UI::ThemeId>(index));
        rig.Fill();
        const UI::Theme& theme = rig.theme;
        const Rectangle bounds = rig.tabs->Bounds();
        const int32_t bottom = bounds.y + bounds.height - 1;
        const Rectangle first = rig.Tab(0);
        const Rectangle second = rig.Tab(1);
        // The line runs the whole width, in the gaps and past the tabs too.
        CHECK(rig.Pixel(bounds.x + bounds.width - 5, bottom) == Rgb(theme.line));
        CHECK(rig.Pixel(bounds.x + bounds.width - 5, bottom - 1) == rig.Surface());
        CHECK(rig.Pixel(first.x + first.width + 1, bottom) == Rgb(theme.line));
        // The selected tab's underline is two rows, covering the line.
        for (int32_t x = first.x; x < first.x + first.width; ++x)
        {
            CHECK(rig.Pixel(x, bottom) == Rgb(theme.accent));
            CHECK(rig.Pixel(x, bottom - 1) == Rgb(theme.accent));
            CHECK(rig.Pixel(x, bottom - 2) != Rgb(theme.accent));
        }
        CHECK(rig.Pixel(first.x + first.width, bottom - 1) != Rgb(theme.accent));
        // The others have none.
        for (int32_t x = second.x; x < second.x + second.width; ++x)
        {
            CHECK(rig.Pixel(x, bottom) == Rgb(theme.line));
            CHECK(rig.Pixel(x, bottom - 1) != Rgb(theme.accent));
        }
        // Text: the selected one in `text`, the rest in `muted`.
        const Rectangle text_area{first.x, first.y, first.width, first.height - 2};
        const Rectangle second_area{second.x, second.y, second.width, second.height - 2};
        CHECK(HasColor(rig, text_area, Rgb(theme.text)));
        CHECK(HasColor(rig, second_area, Rgb(theme.muted)));
        if (Rgb(theme.text) != Rgb(theme.muted))
        {
            CHECK_FALSE(HasColor(rig, text_area, Rgb(theme.muted)));
            CHECK_FALSE(HasColor(rig, second_area, Rgb(theme.text)));
        }
    }
}

TEST_CASE("ui tabs hover turns the text to `text` and nothing else", "[ui]")
{
    TabRig rig;
    rig.Fill();
    const Rectangle second = rig.Tab(1);
    const Rectangle area{second.x, second.y, second.width, second.height - 2};
    CHECK(HasColor(rig, area, Rgb(rig.theme.muted)));
    rig.driver.Enter(second.x + 12, second.y + 10);
    rig.driver.Move(second.x + 12, second.y + 10);
    rig.driver.Settle();
    CHECK(HasColor(rig, area, Rgb(rig.theme.text)));
    CHECK_FALSE(HasColor(rig, area, Rgb(rig.theme.muted)));
    CHECK(rig.Pixel(second.x + 5, second.y + second.height - 1) == Rgb(rig.theme.line));
    // The gap between tabs is no tab.
    rig.driver.Move(second.x - 1, second.y + 10);
    rig.driver.Settle();
    CHECK(HasColor(rig, area, Rgb(rig.theme.muted)));
    rig.driver.Move(second.x + 12, second.y + 10);
    rig.driver.Leave();
    rig.driver.Settle();
    CHECK(HasColor(rig, area, Rgb(rig.theme.muted)));
}

TEST_CASE("ui tabs: the first tab is selected, SetSelected says nothing", "[ui]")
{
    TabRig rig;
    CHECK(rig.tabs->Selected() == 0);
    CHECK_FALSE(rig.tabs->Focusable());
    int calls = 0;
    rig.tabs->SetOnChanged([&calls](size_t) { ++calls; });
    rig.Fill();
    CHECK(rig.tabs->Selected() == 0);
    CHECK(rig.tabs->Focusable());
    rig.tabs->SetSelected(2);
    CHECK(rig.tabs->Selected() == 2);
    rig.tabs->SetSelected(9);
    CHECK(rig.tabs->Selected() == 2);
    CHECK(calls == 0);
    CHECK(rig.tabs->GetRole() == UI::Role::TabList);
}

TEST_CASE("ui tabs select by a click that presses and releases on the same tab", "[ui]")
{
    TabRig rig;
    rig.Fill();
    std::vector<size_t> changes;
    rig.tabs->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    const Rectangle second = rig.Tab(1);
    const Rectangle third = rig.Tab(2);
    rig.driver.Click(second.x + 5, second.y + 8);
    CHECK(rig.tabs->Selected() == 1);
    CHECK(changes == std::vector<size_t>{1});
    // A click on the selected tab says nothing.
    rig.driver.Click(second.x + 5, second.y + 8);
    CHECK(changes.size() == 1);
    // Press on one, release on another: nothing.
    rig.driver.Press(third.x + 5, third.y + 8);
    rig.driver.Move(second.x + 5, second.y + 8);
    rig.driver.Release(second.x + 5, second.y + 8);
    CHECK(rig.tabs->Selected() == 1);
    // Press and release in the gap, or on the empty part of the bar.
    rig.driver.Click(second.x + second.width + 1, second.y + 8);
    rig.driver.Click(third.x + third.width + 30, third.y + 8);
    CHECK(rig.tabs->Selected() == 1);
    // Out of the bar and back, then released on the tab: it counts, as the button's does.
    rig.driver.Press(third.x + 5, third.y + 8);
    rig.driver.Move(third.x + 5, third.y + 60);
    rig.driver.Move(third.x + 6, third.y + 8);
    rig.driver.Release(third.x + 6, third.y + 8);
    CHECK(rig.tabs->Selected() == 2);
    // A click focuses without the ring.
    CHECK(rig.window.Focus() == rig.tabs);
    CHECK_FALSE(rig.window.FocusRingShown());
}

TEST_CASE("ui tabs arrows move and wrap, Home and End go to the ends", "[ui]")
{
    TabRig rig;
    rig.Fill();
    std::vector<size_t> changes;
    rig.tabs->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == rig.tabs);
    CHECK(rig.window.FocusRingShown());
    rig.driver.Tap(KeyRight);
    CHECK(rig.tabs->Selected() == 1);
    rig.driver.Tap(KeyDown);
    CHECK(rig.tabs->Selected() == 2);
    rig.driver.Tap(KeyRight);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.tabs->Selected() == 2);
    rig.driver.Tap(KeyUp);
    CHECK(rig.tabs->Selected() == 1);
    rig.driver.Tap(KeyHome);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.tabs->Selected() == 2);
    CHECK(changes == std::vector<size_t>{1, 2, 0, 2, 1, 0, 2});
    // A held key repeats; Control and Alt are not arrows.
    rig.driver.Key(KeyLeft, UI::KeyAction::Press);
    rig.driver.Key(KeyLeft, UI::KeyAction::Repeat);
    rig.driver.Key(KeyLeft, UI::KeyAction::Release);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(KeyRight, UI::Mask(UI::Modifier::Control));
    rig.driver.Tap(KeyRight, UI::Mask(UI::Modifier::Alt));
    CHECK(rig.tabs->Selected() == 0);
}

TEST_CASE("ui tabs are one Tab stop", "[ui]")
{
    TabRig rig;
    rig.Fill();
    auto outside = std::make_unique<UI::PushButton>("After");
    UI::PushButton* after = outside.get();
    rig.window.GetRoot().Content()->Add(std::move(outside));
    rig.driver.Settle();
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == rig.tabs);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == after);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == rig.tabs);
    // Arrows in the bar do not move the focus.
    rig.driver.Tap(KeyRight);
    CHECK(rig.window.Focus() == rig.tabs);
}

TEST_CASE("ui tabs disabled bar is faded, takes no focus and no click", "[ui]")
{
    TabRig rig;
    rig.Fill();
    const Rectangle first = rig.Tab(0);
    const Rectangle second = rig.Tab(1);
    const uint32_t line_color = rig.Pixel(second.x + 3, second.y + second.height - 1);
    rig.tabs->SetEnabled(false);
    rig.driver.Settle();
    CHECK(rig.Pixel(second.x + 3, second.y + second.height - 1) != line_color);
    rig.driver.Click(second.x + 5, second.y + 8);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == nullptr);
    // The selected tab's underline fades with the rest.
    CHECK(rig.Pixel(first.x + 3, first.y + first.height - 1) != Rgb(rig.theme.accent));
}

TEST_CASE("ui tabs: the callback may remove the bar", "[ui]")
{
    TabRig rig;
    rig.Fill();
    UI::Widget* content = rig.window.GetRoot().Content();
    rig.tabs->SetOnChanged([&](size_t) { content->Remove(*rig.tabs); });
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    CHECK(content->ChildCount() == 0);
    rig.driver.Tap(KeyRight);
    rig.driver.Click(40, 30);
}

TEST_CASE("ui tabs: the click callback may remove the bar", "[ui]")
{
    TabRig rig;
    rig.Fill();
    UI::Widget* content = rig.window.GetRoot().Content();
    rig.tabs->SetOnChanged([&](size_t) { content->Remove(*rig.tabs); });
    const Rectangle second = rig.Tab(1);
    rig.driver.Click(second.x + 5, second.y + 8);
    rig.driver.Settle();
    CHECK(content->ChildCount() == 0);
}

TEST_CASE("ui tabs wider than the window are cut, and a keyboard selection scrolls a view", "[ui]")
{
    Rig rig({120, 60});
    auto bar = std::make_unique<UI::TabBar>();
    UI::TabBar& tabs = *bar;
    for (const char* name : {"Processes", "Performance", "Services", "Startup", "Network"})
    {
        tabs.AddTab(name);
    }
    rig.Use(std::move(bar));
    REQUIRE(rig.view->HorizontalBarShown());
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == &tabs);
    for (size_t index = 1; index < 5; ++index)
    {
        rig.driver.Tap(KeyRight);
        const Rectangle tab = tabs.TabRectangle(index);
        CHECK(tab.x - rig.view->OffsetX() >= 0);
        CHECK(tab.x + tab.width - rig.view->OffsetX() <= rig.view->ViewportSize().width);
    }
    CHECK(rig.view->OffsetX() > 0);
    rig.driver.Tap(KeyHome);
    CHECK(rig.view->OffsetX() == 0);
}

TEST_CASE("ui tabs: a bar with no tabs is empty and takes nothing", "[ui]")
{
    TabRig rig;
    rig.driver.Settle();
    CHECK(rig.tabs->TabCount() == 0);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == nullptr);
    rig.driver.Click(Origin + 5, Origin + 5);
    rig.driver.Tap(KeyRight);
    CHECK(rig.tabs->TabText(0).empty());
}

TEST_CASE("ui tabs painted by damage equal a repaint", "[ui]")
{
    TabRig rig;
    rig.Fill();
    std::mt19937 random(3);
    for (int round = 0; round < 60; ++round)
    {
        switch (random() % 4)
        {
        case 0:
            rig.driver.Tap(KeyRight);
            break;
        case 1:
            rig.driver.Move(Origin + static_cast<int32_t>(random() % 250), Origin + 10);
            break;
        case 2:
            rig.driver.Tap(UI::KeyTab);
            break;
        default:
            rig.tabs->SetSelected(random() % 3);
            break;
        }
        rig.driver.Settle();
        const std::vector<uint32_t> damaged = rig.driver.Pixels();
        rig.window.GetRoot().InvalidateAll();
        rig.driver.Settle();
        REQUIRE(rig.driver.Pixels() == damaged);
    }
}

// Sheets: one picture per control and theme, pinned by checksum (render_support.h).
namespace
{

// The pins are in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t ScrollPins[UI::ThemeCount] = {0x03c40d84, 0xee6f7c34, 0x016f9c87, 0xfb004027, 0xcd44d8c5, 0x877a14c0, 0xd9cdad58, 0x87aacd94};
constexpr uint32_t TabsPins[UI::ThemeCount] = {0xc81e2053, 0x2a246c34, 0xff6b1180, 0x9b368557, 0x486f68cb, 0x570e4c99, 0xbc52f5ae, 0x2ce1bbcb};

class Spacer : public UI::Widget
{
public:
    explicit Spacer(UI::Size size) : m_size(size)
    {
    }

    UI::Size Measure(int32_t) override
    {
        return m_size;
    }

private:
    UI::Size m_size;
};

// The prototype's sample: 14 lines of mono text in a 520 px wide content.
std::unique_ptr<UI::Widget> SampleContent(int32_t width, int lines, bool narrow)
{
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetPadding({8, 6, 8, 6});
    for (int line = 0; line < lines; ++line)
    {
        column->Add(std::make_unique<UI::Label>(
            narrow ? "log-" + std::to_string(line + 1) + ".txt"
                   : "/home/screenshots/desktop-" + std::to_string(line + 1) + ".bmp",
            UI::TypeRole::Mono));
    }
    if (width > 0)
    {
        column->Add(std::make_unique<Spacer>(UI::Size{width, 1}));
    }
    return column;
}

struct ScrollState
{
    int32_t x = 0;
    int32_t y = 0;
    bool hover_thumb = false;
    bool drag_thumb = false;
    bool focus = false;
    bool disabled = false;
};

UITest::SheetCell ScrollCell(const std::string& name, int32_t content_width, int lines,
                             bool narrow, const ScrollState& state)
{
    return {name, {170, 160},
            [=](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto scroll = std::make_unique<UI::ScrollView>();
                scroll->SetLayout(Start());
                scroll->SetPreferredSize({130, 118});
                UI::ScrollView* raw = scroll.get();
                raw->SetContent(SampleContent(content_width, lines, narrow));
                raw->SetFocusable(true);
                column->Add(std::move(scroll));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                raw->ScrollTo(state.x, state.y);
                driver.Settle();
                const Rectangle bounds = raw->Bounds();
                if (state.focus)
                {
                    driver.window.SetFocus(raw, UI::FocusSource::Keyboard);
                }
                if (state.hover_thumb || state.drag_thumb)
                {
                    const UI::Size viewport = raw->ViewportSize();
                    const UI::ScrollView::Thumb thumb = UI::ScrollView::ThumbFor(
                        viewport.height, viewport.height, raw->ContentSize().height, raw->OffsetY());
                    const int32_t x = bounds.x + viewport.width + 6;
                    const int32_t y = bounds.y + thumb.position + thumb.length / 2;
                    driver.Enter(x, y);
                    driver.Move(x, y);
                    if (state.drag_thumb)
                    {
                        driver.Press(x, y);
                    }
                }
                if (state.disabled)
                {
                    raw->SetEnabled(false);
                }
            }};
}

std::vector<UITest::SheetCell> ScrollCells()
{
    ScrollState scrolled;
    scrolled.x = 70;
    scrolled.y = 60;
    ScrollState hover;
    hover.y = 40;
    hover.hover_thumb = true;
    ScrollState drag;
    drag.y = 40;
    drag.drag_thumb = true;
    ScrollState focus;
    focus.focus = true;
    ScrollState disabled;
    disabled.y = 30;
    disabled.disabled = true;
    return {
        ScrollCell("both bars, at the start", 520, 14, false, {}),
        ScrollCell("both bars, scrolled", 520, 14, false, scrolled),
        ScrollCell("hovered thumb", 520, 14, false, hover),
        ScrollCell("dragged thumb", 520, 14, false, drag),
        ScrollCell("vertical only", 0, 14, true, scrolled),
        ScrollCell("horizontal only", 520, 3, true, scrolled),
        ScrollCell("no bars", 0, 3, true, {}),
        ScrollCell("focus ring", 520, 14, false, focus),
        ScrollCell("disabled", 520, 14, false, disabled),
    };
}

enum class TabsState
{
    First,
    Middle,
    Last,
    Hover,
    Focus,
    Disabled,
    Wide,
};

UITest::SheetCell TabsCell(const std::string& name, TabsState state)
{
    return {name, {state == TabsState::Wide ? 420 : 300, 70},
            [state](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto bar = std::make_unique<UI::TabBar>();
                UI::TabBar* raw = bar.get();
                for (const char* text : {"General", "Sharing", "Details"})
                {
                    raw->AddTab(text);
                }
                column->Add(std::move(bar));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                switch (state)
                {
                case TabsState::Middle:
                    raw->SetSelected(1);
                    break;
                case TabsState::Last:
                    raw->SetSelected(2);
                    break;
                case TabsState::Hover:
                {
                    const Rectangle bounds = raw->Bounds();
                    const Rectangle tab = raw->TabRectangle(1);
                    driver.Enter(bounds.x + tab.x + 12, bounds.y + 10);
                    driver.Move(bounds.x + tab.x + 12, bounds.y + 10);
                    break;
                }
                case TabsState::Focus:
                    raw->SetSelected(1);
                    driver.window.SetFocus(raw, UI::FocusSource::Keyboard);
                    break;
                case TabsState::Disabled:
                    raw->SetSelected(1);
                    raw->SetEnabled(false);
                    break;
                default:
                    break;
                }
            }};
}

std::vector<UITest::SheetCell> TabsCells()
{
    return {
        TabsCell("first selected", TabsState::First),
        TabsCell("middle selected", TabsState::Middle),
        TabsCell("last selected", TabsState::Last),
        TabsCell("hover on the second", TabsState::Hover),
        TabsCell("focus ring", TabsState::Focus),
        TabsCell("disabled", TabsState::Disabled),
        TabsCell("wide bar", TabsState::Wide),
    };
}

} // namespace

TEST_CASE("ui scroll view sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("scroll-view", ScrollPins, ScrollCells(), 3);
}

TEST_CASE("ui tabs sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("tabs", TabsPins, TabsCells(), 2);
}
