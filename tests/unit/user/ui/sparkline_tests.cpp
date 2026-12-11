#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/ui/art.h"
#include "user/ui/controls/sparkline.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/tokens.h"
#include "user/ui/window.h"

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using UI::Sparkline;
using UITest::Driver;

namespace
{

constexpr int32_t Width = 200;
constexpr int32_t Height = 48;
constexpr int32_t Line = Sparkline::LineWidth;

int32_t Top(const std::vector<uint64_t>& values, uint64_t scale, int32_t x, int32_t width = Width,
            int32_t height = Height, int32_t line = Line)
{
    return Sparkline::LineTop(values.data(), values.size(), scale, width, height, line, x);
}

std::vector<uint64_t> Same(uint64_t value, size_t count)
{
    return std::vector<uint64_t>(count, value);
}

// A window as large as one graph, with it filling the window.
class Rig
{
public:
    explicit Rig(UI::Tone tone = UI::Tone::Accent)
        : host({Width, Height}), window(host), driver(host, window),
          theme(UI::BaseTheme(UI::ThemeId::Dusk))
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTheme(theme);
        auto graph = std::make_unique<Sparkline>(tone);
        line = graph.get();
        window.GetRoot().SetContent(std::move(graph));
        driver.Settle();
    }

    void Redraw()
    {
        window.GetRoot().Layout();
        window.Frame(driver.now);
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return host.WindowPixels().PixelAt(x, y) & 0x00FFFFFFU;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    Sparkline* line = nullptr;
};

} // namespace

TEST_CASE("sparkline T25: no points draw no line, and nothing outside the graph does", "[sparkline]")
{
    CHECK(Top({}, 100, 5) == -1);
    const std::vector<uint64_t> one = {50};
    CHECK(Top(one, 100, -1) == -1);
    CHECK(Top(one, 100, Width) == -1);
    CHECK(Top(one, 100, 5, Width, Line - 1) == -1);
}

TEST_CASE("sparkline T25: one point is at the right edge and the graph grows from there",
          "[sparkline]")
{
    const std::vector<uint64_t> one = {50};
    CHECK(Top(one, 100, Width - 1) == 23);
    CHECK(Top(one, 100, Width - 2) == -1);
    CHECK(Top(one, 100, 0) == -1);

    // Two points: slots 38 and 39 of 40, at columns 193 and 199.
    const std::vector<uint64_t> two = {0, 100};
    CHECK(Top(two, 100, 192) == -1);
    CHECK(Top(two, 100, 193) == Height - Line);
    CHECK(Top(two, 100, 199) == 0);
    CHECK(Top(two, 100, 196) == 23);
}

TEST_CASE("sparkline T25: forty points, flat and full", "[sparkline]")
{
    const std::vector<uint64_t> empty = Same(0, 40);
    const std::vector<uint64_t> full = Same(100, 40);
    const std::vector<uint64_t> half = Same(50, 40);
    for (int32_t x = 0; x < Width; ++x)
    {
        CHECK(Top(empty, 100, x) == Height - Line);
        CHECK(Top(full, 100, x) == 0);
        CHECK(Top(half, 100, x) == 23);
    }
}

TEST_CASE("sparkline T25: a ramp rises by whole pixels without a gap in the columns",
          "[sparkline]")
{
    std::vector<uint64_t> ramp;
    for (uint64_t value = 0; value < 40; ++value)
    {
        ramp.push_back(value);
    }
    int32_t previous = Top(ramp, 39, 0);
    CHECK(previous == Height - Line);
    for (int32_t x = 1; x < Width; ++x)
    {
        const int32_t top = Top(ramp, 39, x);
        CHECK(top <= previous);
        CHECK(top >= 0);
        previous = top;
    }
    CHECK(previous == 0);
    // At 40 columns each point has its own.
    for (int32_t x = 0; x < 40; ++x)
    {
        const int32_t expected = static_cast<int32_t>((2 * 46 * (39 - x) + 39) / (2 * 39));
        CHECK(Top(ramp, 39, x, 40) == expected);
    }
}

TEST_CASE("sparkline T25: a value over the scale stops at the top, a scale of 0 is flat",
          "[sparkline]")
{
    CHECK(Top(Same(500, 40), 100, 10) == 0);
    CHECK(Top(Same(500, 40), 0, 10) == Height - Line);
}

TEST_CASE("sparkline T25: geometry is integer at any scale and near 2^60", "[sparkline]")
{
    const std::vector<uint64_t> huge = {uint64_t{1} << 60, (uint64_t{1} << 60) / 2, 0};
    for (int32_t x = 197; x < Width; ++x)
    {
        const int32_t top = Top(huge, uint64_t{1} << 60, x);
        CHECK(top >= 0);
        CHECK(top <= Height - Line);
    }
    CHECK(Top(huge, uint64_t{1} << 60, 199) == Height - Line);
    CHECK(Top(Same(1, 40), 1, 0, 400, 96, 4) == 0);
}

TEST_CASE("sparkline: the last 40 values are kept and the scale follows the mode", "[sparkline]")
{
    Sparkline graph;
    std::vector<uint64_t> values;
    for (uint64_t value = 0; value < 50; ++value)
    {
        values.push_back(value);
    }
    graph.SetPoints(values.data(), values.size());
    CHECK(graph.Count() == 40);
    CHECK(graph.At(0) == 10);
    CHECK(graph.At(39) == 49);
    CHECK(graph.At(40) == 0);

    graph.SetMaximum(1000);
    CHECK(graph.Ceiling() == 1000);
    graph.SetAutoMaximum(100);
    CHECK(graph.Ceiling() == 100);
    graph.SetAutoMaximum(20);
    CHECK(graph.Ceiling() == 49);
    graph.SetMaximum(0);
    CHECK(graph.Ceiling() == 0);
}

TEST_CASE("sparkline: a reader sees an image with the owner's label", "[sparkline]")
{
    Sparkline graph;
    graph.SetLabel("CPU 0 history");
    CHECK(graph.GetRole() == UI::Role::Image);
    CHECK(graph.Label() == "CPU 0 history");
}

TEST_CASE("sparkline: the line is in the tone's colour and the fill is a fifth of it",
          "[sparkline]")
{
    Rig rig;
    const std::vector<uint64_t> half = Same(50, 40);
    rig.line->SetMaximum(100);
    rig.line->SetPoints(half.data(), half.size());
    rig.Redraw();
    const uint32_t accent = rig.theme.accent & 0x00FFFFFFU;
    CHECK(rig.Pixel(100, 23) == accent);
    CHECK(rig.Pixel(100, 24) == accent);
    CHECK(rig.Pixel(100, 22) != accent);
    const uint32_t below = rig.Pixel(100, 30);
    CHECK(below != accent);
    CHECK(below == rig.Pixel(100, Height - 1));
    const uint32_t above = rig.Pixel(100, 5);
    CHECK(below != above);
    // A fifth of the way from the window's colour to the line's, channel by channel.
    for (const int shift : {0, 8, 16})
    {
        const int32_t back = static_cast<int32_t>((above >> shift) & 0xFF);
        const int32_t line = static_cast<int32_t>((accent >> shift) & 0xFF);
        const int32_t got = static_cast<int32_t>((below >> shift) & 0xFF);
        CHECK(std::abs(got - (back + (line - back) * 20 / 100)) <= 2);
    }
}

TEST_CASE("sparkline: fewer than 40 points leave the left empty", "[sparkline]")
{
    Rig rig;
    const std::vector<uint64_t> few = Same(100, 4);
    rig.line->SetMaximum(100);
    rig.line->SetPoints(few.data(), few.size());
    rig.Redraw();
    const uint32_t accent = rig.theme.accent & 0x00FFFFFFU;
    CHECK(rig.Pixel(Width - 1, 0) == accent);
    CHECK(rig.Pixel(Width - 1, 1) == accent);
    CHECK(rig.Pixel(10, 0) != accent);
    CHECK(rig.Pixel(10, Height - 1) == rig.Pixel(10, 0));
}
