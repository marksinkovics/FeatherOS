#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/frame_menu.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/menu.h"
#include "user/graphics/canvas.h"
#include "user/graphics/nine_slice.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Graphics::Rectangle;
using Graphics::Region;
using Graphics::Surface;

namespace
{

constexpr int32_t Margin = 40;

void Setup()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    UITest::UseSystemFonts();
}

Desktop::MenuLook LookOf(uint32_t theme, uint32_t workspaces, int selected, bool force_quit,
                         Wm::Zone zone = Wm::Zone::None, uint32_t workspace = 1)
{
    Wm::MenuContext context;
    context.zone = zone;
    context.workspace = workspace;
    context.workspace_count = workspaces;
    context.unresponsive = force_quit;
    Wm::Menu menu;
    menu.Open(1, context, false, {1024, 768});
    menu.Select(selected);
    return Desktop::MakeMenuLook(menu, Desktop::MenuWidth(menu.Items()),
                                 UI::BaseTheme(static_cast<UI::ThemeId>(theme)));
}

Surface Flat(int32_t width, int32_t height, uint32_t seed)
{
    Surface target(width, height);
    if (seed == 0)
    {
        target.Fill(0);
        return target;
    }
    std::mt19937 random(seed);
    uint32_t* pixels = target.Pixels();
    for (int64_t index = 0; index < static_cast<int64_t>(width) * height; ++index)
    {
        pixels[index] = random() & 0x00FFFFFFU;
    }
    return target;
}

// The node, at (Margin, Margin) of the target less where its shadow reaches.
void PaintNode(const Desktop::NodePainter& painter, Surface& target, const Rectangle& node,
               const Rectangle* clip = nullptr)
{
    Graphics::Canvas canvas(target);
    canvas.Translate(Margin, Margin);
    canvas.ClipTo(clip != nullptr ? *clip : Rectangle{0, 0, node.width, node.height});
    painter.Paint(canvas);
}

} // namespace

TEST_CASE("the menu is at least 190 wide and as wide as its widest row", "[frame_menu]")
{
    Setup();
    const Desktop::MenuLook look = LookOf(0, 9, -1, true);
    CHECK(look.box.width >= Wm::MenuMinimumWidth);
    CHECK(look.box.height == 541);
    std::vector<Wm::MenuItem> items = Wm::Menu::WindowItems({});
    const int32_t base = Desktop::MenuWidth(items);
    Wm::MenuItem wide;
    wide.text = std::string(80, 'M');
    items.push_back(wide);
    CHECK(Desktop::MenuWidth(items) > base);
    // A header's or separator's text never widens it.
    std::vector<Wm::MenuItem> narrow;
    Wm::MenuItem header;
    header.kind = Wm::MenuItem::Kind::Header;
    header.text = std::string(80, 'M');
    narrow.push_back(header);
    CHECK(Desktop::MenuWidth(narrow) == Wm::MenuMinimumWidth);
    CHECK(Desktop::MenuWidth({}) == Wm::MenuMinimumWidth);
}

TEST_CASE("the node reaches as far as the menu's shadow, and not at all in a theme without one",
          "[frame_menu]")
{
    Setup();
    const Desktop::MenuLook dusk = LookOf(0, 4, -1, false);
    const Rectangle node = Desktop::MenuNodeRectangle(dusk);
    CHECK(node.x < 0);
    CHECK(node.y < 0);
    CHECK(node.x + node.width > dusk.box.width);
    CHECK(node.y + node.height > dusk.box.height);
    const UI::ShadowSpec& spec = UI::ShadowSpecOf(UI::ShadowRole::Menu);
    const Rectangle reach = Graphics::ShadowBounds({0, 0, dusk.box.width, dusk.box.height},
                                                   spec.offset_y, spec.blur);
    CHECK(node.x == reach.x);
    CHECK(node.y == reach.y);
    CHECK(node.width == reach.width);
    CHECK(node.height == reach.height);
    const Desktop::MenuLook contrast = LookOf(6, 4, -1, false);
    REQUIRE((contrast.theme.shadow >> 24) == 0);
    const Rectangle bare = Desktop::MenuNodeRectangle(contrast);
    CHECK(bare.x == 0);
    CHECK(bare.y == 0);
    CHECK(bare.width == contrast.box.width);
    CHECK(bare.height == contrast.box.height);
}

TEST_CASE("the opaque area is the box less its four rounded corners", "[frame_menu]")
{
    Setup();
    const Desktop::MenuLook look = LookOf(0, 4, -1, false);
    const Region opaque = Desktop::MenuOpaque(look);
    const int32_t w = look.box.width;
    const int32_t h = look.box.height;
    CHECK(opaque.Contains(w / 2, h / 2));
    CHECK(opaque.Contains(6, 0));
    CHECK(opaque.Contains(0, 6));
    CHECK(opaque.Contains(w - 7, h - 1));
    CHECK_FALSE(opaque.Contains(0, 0));
    CHECK_FALSE(opaque.Contains(w - 1, 0));
    CHECK_FALSE(opaque.Contains(0, h - 1));
    CHECK_FALSE(opaque.Contains(w - 1, h - 1));
    CHECK_FALSE(opaque.Contains(-1, 10));
    CHECK_FALSE(opaque.Contains(w, 10));
}

TEST_CASE("the painter writes every pixel it claims opaque, whatever the target held",
          "[frame_menu]")
{
    Setup();
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        for (const int selected : {-1, 0, 1, 4, 13})
        {
            const Desktop::MenuLook look = LookOf(theme, 4, selected, selected == 13);
            const Rectangle node = Desktop::MenuNodeRectangle(look);
            const Region opaque = Desktop::MenuOpaque(look);
            const Desktop::MenuPainter painter(look);
            Surface flat = Flat(node.width + 2 * Margin, node.height + 2 * Margin, 0);
            Surface noise = Flat(node.width + 2 * Margin, node.height + 2 * Margin, 9);
            PaintNode(painter, flat, node);
            PaintNode(painter, noise, node);
            for (size_t index = 0; index < opaque.RectangleCount(); ++index)
            {
                // The opaque area is in the box's coordinates; the node's origin is the shadow's.
                const Rectangle r = opaque.RectangleAt(index);
                for (int32_t y = r.y; y < r.y + r.height; ++y)
                {
                    for (int32_t x = r.x; x < r.x + r.width; ++x)
                    {
                        const uint32_t a = flat.PixelAt(x - node.x + Margin, y - node.y + Margin);
                        const uint32_t b = noise.PixelAt(x - node.x + Margin, y - node.y + Margin);
                        if (a != b)
                        {
                            INFO("theme " << theme << " selected " << selected << " at " << x
                                          << "," << y);
                            REQUIRE(a == b);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("the painter draws the same pixels whatever the clip, and nothing outside its node",
          "[frame_menu]")
{
    Setup();
    std::mt19937 random(31);
    for (const uint32_t theme : {0U, 3U, 6U, 7U})
    {
        const Desktop::MenuLook look = LookOf(theme, 9, 5, true, Wm::Zone::Max, 3);
        const Rectangle node = Desktop::MenuNodeRectangle(look);
        const Desktop::MenuPainter painter(look);
        const int32_t width = node.width + 2 * Margin;
        const int32_t height = node.height + 2 * Margin;
        Surface whole = Flat(width, height, 5);
        PaintNode(painter, whole, node);
        // A pixel of the guard ring is what the target held.
        const Surface untouched = Flat(width, height, 5);
        for (int32_t y = 0; y < height; ++y)
        {
            for (int32_t x = 0; x < width; ++x)
            {
                const bool inside = x >= Margin && x < Margin + node.width && y >= Margin &&
                                    y < Margin + node.height;
                if (!inside)
                {
                    REQUIRE(whole.PixelAt(x, y) == untouched.PixelAt(x, y));
                }
            }
        }
        Surface pieces = Flat(width, height, 5);
        for (int round = 0; round < 40; ++round)
        {
            const int32_t x = static_cast<int32_t>(random() % static_cast<uint32_t>(node.width));
            const int32_t y = static_cast<int32_t>(random() % static_cast<uint32_t>(node.height));
            const Rectangle clip{x, y, 1 + static_cast<int32_t>(random() % 120),
                                 1 + static_cast<int32_t>(random() % 160)};
            Surface part = Flat(width, height, 5);
            PaintNode(painter, part, node, &clip);
            // The same pixels as the whole inside the clip, and the target's elsewhere.
            for (int32_t py = 0; py < height; ++py)
            {
                for (int32_t px = 0; px < width; ++px)
                {
                    const int32_t nx = px - Margin;
                    const int32_t ny = py - Margin;
                    const bool in_clip = nx >= clip.x && nx < clip.x + clip.width && ny >= clip.y &&
                                         ny < clip.y + clip.height;
                    const uint32_t want = in_clip ? whole.PixelAt(px, py) : untouched.PixelAt(px, py);
                    if (part.PixelAt(px, py) != want)
                    {
                        INFO("theme " << theme << " clip " << clip.x << "," << clip.y << " "
                                      << clip.width << "x" << clip.height << " pixel " << nx
                                      << "," << ny);
                        REQUIRE(part.PixelAt(px, py) == want);
                    }
                }
            }
        }
    }
}

TEST_CASE("spot pixels of the menu in dusk", "[frame_menu]")
{
    Setup();
    const UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    const Desktop::MenuLook look = LookOf(0, 2, 1, false);
    const Rectangle node = Desktop::MenuNodeRectangle(look);
    const Desktop::MenuPainter painter(look);
    Surface target = Flat(node.width + 2 * Margin, node.height + 2 * Margin, 0);
    PaintNode(painter, target, node);
    auto at = [&](int32_t x, int32_t y)
    { return target.PixelAt(x - node.x + Margin, y - node.y + Margin) | 0xFF000000U; };
    const int32_t w = look.box.width;
    // The 1 px border, away from the corners, and the raised fill inside.
    CHECK(at(w / 2, 0) == theme.line);
    CHECK(at(0, 60) == theme.line);
    CHECK(at(w - 1, 60) == theme.line);
    CHECK(at(w / 2, look.box.height - 1) == theme.line);
    CHECK(at(w - 3, 60) == theme.raised);
    // The selected row (Maximize, the second) is the accent's, the first is not.
    CHECK(at(5 + 2, 5 + 24 + 12) == theme.accent);
    CHECK(at(w - 5 - 2, 5 + 24 + 12) == theme.accent);
    CHECK(at(5 + 2, 5 + 12) == theme.raised);
    // The separator under the second row is a line across.
    CHECK(at(w / 2, 5 + 48 + 4) == theme.line);
    CHECK(at(w / 2, 5 + 48 + 2) == theme.raised);
    // A shadow below the box, not above it as far.
    CHECK(at(w / 2, look.box.height + 2) != theme.raised);
}

TEST_CASE("a checked workspace row has its check and an unchecked one has none", "[frame_menu]")
{
    Setup();
    const Desktop::MenuLook one = LookOf(0, 4, -1, false, Wm::Zone::None, 1);
    const Desktop::MenuLook two = LookOf(0, 4, -1, false, Wm::Zone::None, 2);
    const Rectangle node = Desktop::MenuNodeRectangle(one);
    Surface first = Flat(node.width + 2 * Margin, node.height + 2 * Margin, 0);
    Surface second = Flat(node.width + 2 * Margin, node.height + 2 * Margin, 0);
    PaintNode(Desktop::MenuPainter(one), first, node);
    PaintNode(Desktop::MenuPainter(two), second, node);
    // The check column of Workspace 1 (row 12) and 2 (row 13), from the row's left edge + 8.
    auto ink = [&](const Surface& target, int row)
    {
        Wm::Menu menu;
        menu.Open(1, {}, false, {1024, 768});
        const int32_t top = 5 + menu.ItemTop(static_cast<size_t>(row));
        int count = 0;
        for (int32_t y = top; y < top + Wm::MenuRowHeight; ++y)
        {
            for (int32_t x = 5 + 8; x < 5 + 8 + 12; ++x)
            {
                count += (target.PixelAt(x - node.x + Margin, y - node.y + Margin) |
                          0xFF000000U) != one.theme.raised;
            }
        }
        return count;
    };
    CHECK(ink(first, 12) > 10);
    CHECK(ink(first, 13) == 0);
    CHECK(ink(second, 12) == 0);
    CHECK(ink(second, 13) > 10);
}

TEST_CASE("a scene painted by damage equals one painted whole, as the menu changes", "[frame_menu]")
{
    Setup();
    constexpr int32_t Width = 420;
    constexpr int32_t Height = 620;
    Surface background(Width, Height);
    background.Fill(0x203040);
    std::mt19937 random(8);
    Desktop::Scene scene;
    scene.SetOutput(Width, Height);
    scene.SetSource(scene.Add(Desktop::Layer::Background), &background);
    const Desktop::NodeId node = scene.Add(Desktop::Layer::Top);
    Desktop::FrameMenu menu;
    Surface target(Width, Height);
    target.Fill(0);
    scene.Paint(&target);
    bool shown = false;
    int32_t at_x = 0;
    int32_t at_y = 0;
    for (int step = 0; step < 60; ++step)
    {
        if (shown && random() % 7 == 0)
        {
            menu.Hide(scene, node);
            shown = false;
        }
        else
        {
            const uint32_t theme = random() % 3 == 0 ? 6 : 0;
            at_x = static_cast<int32_t>(random() % 300) - 20;
            at_y = static_cast<int32_t>(random() % 250) - 20;
            menu.Apply(scene, node, at_x, at_y,
                       LookOf(theme, 1 + random() % 9, static_cast<int>(random() % 14) - 1,
                              random() % 2 == 0));
            shown = true;
        }
        scene.Paint(&target);

        Desktop::Scene fresh_scene;
        fresh_scene.SetOutput(Width, Height);
        fresh_scene.SetSource(fresh_scene.Add(Desktop::Layer::Background), &background);
        Desktop::FrameMenu fresh;
        if (shown)
        {
            fresh.Apply(fresh_scene, fresh_scene.Add(Desktop::Layer::Top), at_x, at_y,
                        menu.Look());
        }
        Surface expected(Width, Height);
        expected.Fill(0);
        fresh_scene.Paint(&expected);
        REQUIRE(std::equal(target.Pixels(), target.Pixels() + static_cast<size_t>(Width) * Height,
                           expected.Pixels()));
    }
}
