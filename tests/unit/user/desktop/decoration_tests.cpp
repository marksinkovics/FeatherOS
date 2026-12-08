#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/canvas.h"
#include "user/graphics/nine_slice.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/card.h"
#include "user/ui/fonts.h"
#include "user/ui/tokens.h"
#include "user/ui/render_support.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Desktop::DecorationNodes;
using Desktop::FrameLook;
using Desktop::Scene;
using Desktop::WindowDecoration;
using Graphics::Rectangle;
using Graphics::Region;
using Graphics::Surface;

namespace
{

void Setup()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    UITest::UseSystemFonts();
}

const char* const ThemeSlugs[UI::ThemeCount] = {"dusk",  "airy",  "ink",           "paper",
                                                "ember", "terracotta", "contrast-dark",
                                                "contrast-light"};

FrameLook MakeLook(uint32_t theme, int32_t width, int32_t height, bool focused,
                   Wm::Zone zone = Wm::Zone::None,
                   Wm::ButtonLayout layout = Wm::ButtonLayout::Left,
                   const std::string& title = "System Settings")
{
    FrameLook look;
    look.theme = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
    look.style = Desktop::StyleOf(look.theme, layout);
    look.frame = {width, height};
    look.title = title;
    look.glyph = Desktop::GlyphForApp("settings");
    look.focused = focused;
    look.zone = zone;
    return look;
}

uint32_t Opacity(uint32_t pixel)
{
    return pixel >> 24;
}

// 0 for a flat start, else noise; a premultiplied target gets valid pixels.
Surface MakeTarget(Graphics::PixelFormat format, int32_t width, int32_t height, uint32_t seed)
{
    Surface target(width, height, format);
    if (seed == 0)
    {
        target.Fill(0);
        return target;
    }
    std::mt19937 random(seed);
    uint32_t* pixels = target.Pixels();
    for (int64_t index = 0; index < static_cast<int64_t>(width) * height; ++index)
    {
        const uint32_t r = random();
        if (format == Graphics::PixelFormat::Xrgb)
        {
            pixels[index] = r & 0x00FFFFFFU;
        }
        else
        {
            const uint32_t alpha = r >> 24;
            const uint32_t red = ((r >> 16) & 0xFF) * alpha / 255;
            const uint32_t green = ((r >> 8) & 0xFF) * alpha / 255;
            const uint32_t blue = (r & 0xFF) * alpha / 255;
            pixels[index] = alpha << 24 | red << 16 | green << 8 | blue;
        }
    }
    return target;
}

constexpr int32_t Margin = 8;

// The painter's node at (Margin, Margin), `clip` in node coordinates (the whole node if null).
void PaintNode(const Desktop::NodePainter& painter, Surface& target, int32_t width, int32_t height,
               const Rectangle* clip = nullptr)
{
    Graphics::Canvas canvas(target);
    canvas.Translate(Margin, Margin);
    canvas.ClipTo(clip != nullptr ? *clip : Rectangle{0, 0, width, height});
    painter.Paint(canvas);
}

bool InRegion(const Region& region, int32_t x, int32_t y)
{
    return region.Contains(x, y);
}

const Graphics::PixelFormat Formats[] = {Graphics::PixelFormat::Xrgb,
                                         Graphics::PixelFormat::PremultipliedArgb};

} // namespace

TEST_CASE("Mix is the design's rounded percentage per channel", "[decoration]")
{
    CHECK(Desktop::Mix(0xFF000000U, 0xFFFFFFFFU, 26) == 0xFFBDBDBDU);
    CHECK(Desktop::Mix(0xFFFFFFFFU, 0xFF000000U, 26) == 0xFF424242U);
    CHECK(Desktop::Mix(0xFF102030U, 0xFF102030U, 26) == 0xFF102030U);
    CHECK(Desktop::Mix(0xFF000000U, 0xFFFFFFFFU, 0) == 0xFFFFFFFFU);
    CHECK(Desktop::Mix(0xFF000000U, 0xFFFFFFFFU, 100) == 0xFF000000U);
    // dusk: text e8edf5 over line 3a4860 at 26%: each channel (a * 26 + b * 74 + 50) / 100.
    const UI::Theme& dusk = UI::BaseTheme(UI::ThemeId::Dusk);
    const uint32_t red = (0xE8 * 26 + 0x3A * 74 + 50) / 100;
    const uint32_t green = (0xED * 26 + 0x48 * 74 + 50) / 100;
    const uint32_t blue = (0xF5 * 26 + 0x60 * 74 + 50) / 100;
    CHECK(Desktop::Mix(dusk.text, dusk.line, 26) == (0xFF000000U | red << 16 | green << 8 | blue));
}

TEST_CASE("the style takes its border from the theme, and the app's glyph from its id",
          "[decoration]")
{
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        const Wm::FrameStyle style = Desktop::StyleOf(UI::BaseTheme(static_cast<UI::ThemeId>(theme)),
                                                      Wm::ButtonLayout::Right);
        CHECK(style.border == (theme >= 6 ? 2 : 1));
        CHECK(style.layout == Wm::ButtonLayout::Right);
    }
    CHECK(Desktop::GlyphForApp("files") == UI::GlyphId::Folder);
    CHECK(Desktop::GlyphForApp("terminal") == UI::GlyphId::Term);
    CHECK(Desktop::GlyphForApp("settings") == UI::GlyphId::Sliders);
    CHECK(Desktop::GlyphForApp("elements") == UI::GlyphId::Shapes);
    CHECK(Desktop::GlyphForApp("unknown") == UI::GlyphId::Shapes);
    CHECK(Desktop::GlyphForApp("") == UI::GlyphId::Shapes);
    CHECK(Desktop::GlyphForApp(nullptr) == UI::GlyphId::Shapes);
}

TEST_CASE("radii: 6 outside, the border less inside, none in a zone", "[decoration]")
{
    FrameLook look = MakeLook(0, 262, 142, true);
    CHECK(Desktop::OuterRadius(look) == 6);
    CHECK(Desktop::InnerRadius(look) == 5);
    CHECK(Desktop::ContentRadius(look) == 5);
    look = MakeLook(6, 262, 142, true);
    CHECK(Desktop::InnerRadius(look) == 4);
    look = MakeLook(0, 262, 142, true, Wm::Zone::Left);
    CHECK(Desktop::OuterRadius(look) == 0);
    CHECK(Desktop::InnerRadius(look) == 0);
    CHECK(Desktop::ContentRadius(look) == 0);
    look = MakeLook(0, 140, 35, true);
    CHECK(Desktop::ContentRadius(look) == 1);
    look = MakeLook(0, 4, 4, true);
    CHECK(Desktop::OuterRadius(look) == 2);
}

TEST_CASE("the frame node's shape is the frame less the content and its opaque area less the "
          "corners",
          "[decoration]")
{
    FrameLook look = MakeLook(0, 262, 142, true);
    const Rectangle content = Wm::ContentRect(look.frame, look.style);
    Region shape = Desktop::FrameShape(look);
    // The border, the title bar, the content's bottom corner squares and (no buffer) the whole
    // content area, which the painter fills with `surface`.
    CHECK(shape.Contains(0, 0));
    CHECK(shape.Contains(100, 10));
    CHECK(shape.Contains(content.x + 50, content.y + 50));
    look.buffer = {content.width, content.height};
    shape = Desktop::FrameShape(look);
    CHECK(shape.Contains(0, 100));
    CHECK(shape.Contains(100, 20));
    CHECK_FALSE(shape.Contains(content.x + 50, content.y + 50));
    CHECK_FALSE(shape.Contains(content.x, content.y));
    // The two bottom corner squares of the content, 5 px (the inner radius).
    CHECK(shape.Contains(content.x, content.y + content.height - 1));
    CHECK(shape.Contains(content.x + 4, content.y + content.height - 5));
    CHECK_FALSE(shape.Contains(content.x + 5, content.y + content.height - 5));
    CHECK(shape.Contains(content.x + content.width - 1, content.y + content.height - 1));
    CHECK_FALSE(shape.Contains(content.x + content.width - 6, content.y + content.height - 5));
    // A buffer that does not reach: its bare right and bottom strips are the frame's.
    look.buffer = {100, 40};
    shape = Desktop::FrameShape(look);
    CHECK_FALSE(shape.Contains(content.x + 99, content.y + 39));
    CHECK(shape.Contains(content.x + 100, content.y + 39));
    CHECK(shape.Contains(content.x + 99, content.y + 40));
    // A buffer larger than the content changes nothing.
    look.buffer = {5000, 5000};
    CHECK_FALSE(Desktop::FrameShape(look).Contains(content.x + 50, content.y + 50));

    look = MakeLook(0, 262, 142, true);
    look.buffer = {content.width, content.height};
    const Region opaque = Desktop::FrameOpaque(look);
    for (const int32_t x : {0, 5, 256, 261})
    {
        for (const int32_t y : {0, 5, 136, 141})
        {
            const bool corner = (x < 6 || x >= 256) && (y < 6 || y >= 136);
            CHECK(opaque.Contains(x, y) == !corner);
        }
    }
    Region inside = opaque;
    inside.Subtract(Desktop::FrameShape(look));
    CHECK(inside.Empty());
    // A window in a zone is square and all opaque.
    look.zone = Wm::Zone::Left;
    CHECK(Desktop::FrameOpaque(look) == Desktop::FrameShape(look));
    CHECK(Desktop::FrameOpaque(look).Contains(0, 0));
}

TEST_CASE("the shadow node is hollow where the frame is, and has its corners", "[decoration]")
{
    FrameLook look = MakeLook(0, 262, 142, true);
    const Rectangle bounds = Desktop::ShadowRectangle(look);
    const Region shape = Desktop::ShadowShape(look);
    const int32_t fx = -bounds.x;
    const int32_t fy = -bounds.y;
    CHECK_FALSE(shape.Contains(fx + 100, fy + 70));
    CHECK_FALSE(shape.Contains(fx + 10, fy + 10));
    CHECK_FALSE(shape.Contains(fx + 100, fy));
    CHECK(shape.Contains(fx + 100, fy - 1));
    CHECK(shape.Contains(fx + 100, fy + 142));
    CHECK(shape.Contains(fx - 1, fy + 70));
    CHECK(shape.Contains(0, 0));
    // The rounded corners of the frame show the shadow through them.
    CHECK(shape.Contains(fx, fy));
    CHECK(shape.Contains(fx + 261, fy + 141));
    CHECK(shape.Contains(fx + 5, fy + 5));
    CHECK_FALSE(shape.Contains(fx + 6, fy + 6));
    look.zone = Wm::Zone::Max;
    CHECK_FALSE(Desktop::ShadowShape(look).Contains(fx, fy));
    // Snapped windows keep the shadow (design 1.2).
    CHECK(Desktop::HasShadow(look));
    CHECK(Desktop::ShadowShape(look).Contains(fx + 100, fy + 142));
}

TEST_CASE("the shadows are the tokens' two: unfocused 2/6, focused 10/26 and then 2/6",
          "[decoration]")
{
    const FrameLook unfocused = MakeLook(0, 262, 142, false);
    const FrameLook focused = MakeLook(0, 262, 142, true);
    const Rectangle small = Graphics::ShadowBounds({0, 0, 262, 142}, 2, 6);
    const Rectangle large = Graphics::ShadowBounds({0, 0, 262, 142}, 10, 26);
    const Rectangle u = Desktop::ShadowRectangle(unfocused);
    CHECK(u.x == small.x);
    CHECK(u.y == small.y);
    CHECK(u.width == small.width);
    CHECK(u.height == small.height);
    const Rectangle f = Desktop::ShadowRectangle(focused);
    CHECK(f.x == std::min(small.x, large.x));
    CHECK(f.y == std::min(small.y, large.y));
    CHECK(f.x + f.width == std::max(small.x + small.width, large.x + large.width));
    CHECK(f.y + f.height == std::max(small.y + small.height, large.y + large.height));
    // The focused one reaches further and lower.
    CHECK(f.y + f.height > u.y + u.height);
    CHECK(f.x < u.x);
    // No shadow in a high-contrast theme: its colour has no alpha.
    CHECK(Desktop::HasShadow(unfocused));
    CHECK_FALSE(Desktop::HasShadow(MakeLook(6, 262, 142, true)));
    CHECK_FALSE(Desktop::HasShadow(MakeLook(7, 262, 142, false)));
}

TEST_CASE("the frame writes every pixel it claims opaque, whatever the target held",
          "[decoration]")
{
    Setup();
    const Wm::Size sizes[] = {{262, 142}, {762, 542}, {140, 35}, {141, 40}, {300, 120}};
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        for (const bool focused : {false, true})
        {
            for (const Wm::Zone zone : {Wm::Zone::None, Wm::Zone::Max, Wm::Zone::Left})
            {
                for (const Wm::ButtonLayout layout :
                     {Wm::ButtonLayout::Left, Wm::ButtonLayout::Right})
                {
                    for (const Wm::Size size : sizes)
                    {
                        FrameLook look = MakeLook(theme, size.width, size.height, focused, zone,
                                                  layout, "A title for the bar");
                        look.hovered = Wm::Part::Maximize;
                        const Region opaque = Desktop::FrameOpaque(look);
                        const Desktop::FramePainter painter(look);
                        for (const Graphics::PixelFormat format : Formats)
                        {
                            Surface flat = MakeTarget(format, size.width + 2 * Margin,
                                                      size.height + 2 * Margin, 0);
                            Surface noise = MakeTarget(format, size.width + 2 * Margin,
                                                       size.height + 2 * Margin, 7);
                            PaintNode(painter, flat, size.width, size.height);
                            PaintNode(painter, noise, size.width, size.height);
                            bool same = true;
                            for (size_t index = 0; index < opaque.RectangleCount() && same;
                                 ++index)
                            {
                                const Rectangle r = opaque.RectangleAt(index);
                                for (int32_t y = r.y; y < r.y + r.height && same; ++y)
                                {
                                    for (int32_t x = r.x; x < r.x + r.width; ++x)
                                    {
                                        const uint32_t a = flat.PixelAt(x + Margin, y + Margin);
                                        const uint32_t b = noise.PixelAt(x + Margin, y + Margin);
                                        const bool opaque_pixel =
                                            format == Graphics::PixelFormat::Xrgb ||
                                            Opacity(a) == 255;
                                        if (a != b || !opaque_pixel)
                                        {
                                            same = false;
                                            INFO("theme " << ThemeSlugs[theme] << " focused "
                                                          << focused << " zone "
                                                          << static_cast<int>(zone) << " size "
                                                          << size.width << "x" << size.height
                                                          << " pixel " << x << "," << y);
                                            CHECK(a == b);
                                            CHECK(opaque_pixel);
                                            break;
                                        }
                                    }
                                }
                            }
                            REQUIRE(same);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("the corner squares are not claimed because they are partly transparent",
          "[decoration]")
{
    Setup();
    const FrameLook look = MakeLook(0, 262, 142, true);
    const Desktop::FramePainter painter(look);
    Surface target = MakeTarget(Graphics::PixelFormat::PremultipliedArgb, 262 + 2 * Margin,
                                142 + 2 * Margin, 0);
    PaintNode(painter, target, 262, 142);
    const Region opaque = Desktop::FrameOpaque(look);
    // The very corner is clear; all but the squares is solid, in the whole frame's rectangle.
    CHECK(Opacity(target.PixelAt(Margin, Margin)) == 0);
    CHECK(Opacity(target.PixelAt(Margin + 261, Margin + 141)) == 0);
    CHECK(Opacity(target.PixelAt(Margin + 3, Margin + 1)) > 0);
    bool partial = false;
    for (int32_t y = 0; y < 142; ++y)
    {
        for (int32_t x = 0; x < 262; ++x)
        {
            const uint32_t alpha = Opacity(target.PixelAt(x + Margin, y + Margin));
            if (opaque.Contains(x, y) || (x >= 6 && x < 256) || (y >= 6 && y < 136))
            {
                REQUIRE(alpha == 255);
            }
            partial = partial || (alpha > 0 && alpha < 255);
        }
    }
    CHECK(partial);
    // Nothing outside the node.
    for (int32_t i = 0; i < 262 + 2 * Margin; ++i)
    {
        CHECK(target.PixelAt(i, Margin - 1) == 0);
        CHECK(target.PixelAt(i, Margin + 142) == 0);
    }
}

TEST_CASE("the painters draw the same pixels whatever the clip", "[decoration]")
{
    Setup();
    std::mt19937 random(5);
    const Wm::Size sizes[] = {{262, 142}, {140, 35}, {330, 100}};
    for (const uint32_t theme : {0U, 1U, 6U, 7U})
    {
        for (const bool focused : {false, true})
        {
            for (const Wm::Size size : sizes)
            {
                FrameLook look = MakeLook(theme, size.width, size.height, focused,
                                          random() % 3 == 0 ? Wm::Zone::Max : Wm::Zone::None,
                                          random() % 2 == 0 ? Wm::ButtonLayout::Left
                                                            : Wm::ButtonLayout::Right,
                                          "A longer title than fits in the bar, really it is");
                look.hovered = Wm::Part::Close;
                look.buffer = {size.width / 2, size.height / 2};
                const Desktop::FramePainter frame(look);
                const Desktop::ShadowPainter shadow(look);
                const Rectangle sr = Desktop::ShadowRectangle(look);
                for (const bool use_shadow : {false, true})
                {
                    const int32_t width = use_shadow ? sr.width : size.width;
                    const int32_t height = use_shadow ? sr.height : size.height;
                    const Desktop::NodePainter& painter =
                        use_shadow ? static_cast<const Desktop::NodePainter&>(shadow)
                                   : static_cast<const Desktop::NodePainter&>(frame);
                    for (const Graphics::PixelFormat format : Formats)
                    {
                        const Surface initial =
                            MakeTarget(format, width + 2 * Margin, height + 2 * Margin, 9);
                        Surface whole = initial;
                        PaintNode(painter, whole, width, height);
                        for (int round = 0; round < 12; ++round)
                        {
                            const int32_t x = static_cast<int32_t>(random() % (width + 6)) - 3;
                            const int32_t y = static_cast<int32_t>(random() % (height + 6)) - 3;
                            const Rectangle clip{x, y, static_cast<int32_t>(random() % 80) + 1,
                                                 static_cast<int32_t>(random() % 60) + 1};
                            Surface part = initial;
                            PaintNode(painter, part, width, height, &clip);
                            bool ok = true;
                            for (int32_t py = 0; py < part.Height() && ok; ++py)
                            {
                                for (int32_t px = 0; px < part.Width(); ++px)
                                {
                                    const int32_t nx = px - Margin;
                                    const int32_t ny = py - Margin;
                                    const bool inside = nx >= std::max(0, clip.x) &&
                                                        nx < std::min(width, clip.x + clip.width) &&
                                                        ny >= std::max(0, clip.y) &&
                                                        ny < std::min(height, clip.y + clip.height);
                                    const uint32_t expected =
                                        inside ? whole.PixelAt(px, py) : initial.PixelAt(px, py);
                                    if (part.PixelAt(px, py) != expected)
                                    {
                                        ok = false;
                                        INFO("theme " << theme << " shadow " << use_shadow
                                                      << " clip " << clip.x << "," << clip.y << " "
                                                      << clip.width << "x" << clip.height
                                                      << " pixel " << nx << "," << ny);
                                        CHECK(part.PixelAt(px, py) == expected);
                                        break;
                                    }
                                }
                            }
                            REQUIRE(ok);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("neither painter writes outside its node", "[decoration]")
{
    Setup();
    for (const uint32_t theme : {0U, 6U})
    {
        for (const bool focused : {false, true})
        {
            const FrameLook look = MakeLook(theme, 262, 142, focused);
            const Desktop::FramePainter frame(look);
            const Desktop::ShadowPainter shadow(look);
            const Rectangle sr = Desktop::ShadowRectangle(look);
            for (const bool use_shadow : {false, true})
            {
                const int32_t width = use_shadow ? sr.width : 262;
                const int32_t height = use_shadow ? sr.height : 142;
                const Desktop::NodePainter& painter =
                    use_shadow ? static_cast<const Desktop::NodePainter&>(shadow)
                               : static_cast<const Desktop::NodePainter&>(frame);
                const Surface initial = MakeTarget(Graphics::PixelFormat::Xrgb, width + 2 * Margin,
                                                   height + 2 * Margin, 3);
                Surface painted = initial;
                // The clip is the whole target: only the painter's own limits keep it in.
                Graphics::Canvas canvas(painted);
                canvas.Translate(Margin, Margin);
                painter.Paint(canvas);
                for (int32_t y = 0; y < painted.Height(); ++y)
                {
                    for (int32_t x = 0; x < painted.Width(); ++x)
                    {
                        const bool inside = x >= Margin && x < Margin + width && y >= Margin &&
                                            y < Margin + height;
                        if (!inside)
                        {
                            REQUIRE(painted.PixelAt(x, y) == initial.PixelAt(x, y));
                        }
                    }
                }
            }
        }
    }
}

namespace
{

// A scene with one window at (x, y) on `desk`, painted whole.
Surface RenderWindow(const FrameLook& look, int32_t x, int32_t y, int32_t width, int32_t height,
                     Graphics::Color desk, const Surface* content = nullptr)
{
    Surface target(width, height);
    Scene scene;
    scene.SetOutput(width, height);
    Surface background(width, height);
    background.Fill(desk & Graphics::ColorMask);
    const Desktop::NodeId back = scene.Add(Desktop::Layer::Background);
    scene.SetSource(back, &background);
    DecorationNodes nodes;
    nodes.shadow = scene.Add(Desktop::Layer::Normal);
    nodes.frame = scene.Add(Desktop::Layer::Normal);
    nodes.content = scene.Add(Desktop::Layer::Normal);
    WindowDecoration decoration;
    decoration.Apply(scene, nodes, x, y, look, content);
    scene.Paint(&target);
    return target;
}

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

} // namespace

TEST_CASE("spot pixels of the frame in every theme (design 1.2)", "[decoration]")
{
    Setup();
    constexpr int32_t X = 40;
    constexpr int32_t Y = 30;
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        const UI::Theme& colors = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
        const bool high_contrast = theme >= 6;
        const int32_t b = high_contrast ? 2 : 1;
        for (const bool focused : {false, true})
        {
            INFO("theme " << ThemeSlugs[theme] << " focused " << focused);
            FrameLook look = MakeLook(theme, 262, 142, focused, Wm::Zone::None,
                                      Wm::ButtonLayout::Left, "");
            const Surface plain = RenderWindow(look, X, Y, 400, 260, colors.desk);
            const uint32_t border =
                !focused ? colors.line
                         : (high_contrast ? colors.accent
                                          : Desktop::Mix(colors.text, colors.line, 26));
            // The border: 1 px (2 in high contrast) on every side.
            for (int32_t i = 0; i < b; ++i)
            {
                CHECK(plain.PixelAt(X + i, Y + 70) == Rgb(border));
                CHECK(plain.PixelAt(X + 261 - i, Y + 70) == Rgb(border));
                CHECK(plain.PixelAt(X + 100, Y + i) == Rgb(border));
                CHECK(plain.PixelAt(X + 100, Y + 141 - i) == Rgb(border));
            }
            // The title bar, its last row the 1 px `line`, then the content area's surface.
            CHECK(plain.PixelAt(X + 100, Y + b + 1) ==
                  Rgb(focused ? colors.raised : colors.sunken));
            CHECK(plain.PixelAt(X + 100, Y + b + 30) ==
                  Rgb(focused ? colors.raised : colors.sunken));
            CHECK(plain.PixelAt(X + 100, Y + b + 31) == Rgb(colors.line));
            CHECK(plain.PixelAt(X + 100, Y + b + 32) == Rgb(colors.surface));
            CHECK(plain.PixelAt(X + 131, Y + 100) == Rgb(colors.surface));
            // The rounded corner shows the desk through it, the square one does not.
            CHECK(plain.PixelAt(X, Y) != Rgb(border));
            look.zone = Wm::Zone::Left;
            const Surface square = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(square.PixelAt(X, Y) == Rgb(border));
            CHECK(square.PixelAt(X + 261, Y + 141) == Rgb(border));

            // A hovered button: Close `bad`, the others `line` (inverted, in `text`, in high
            // contrast), 26x24 at b + 6 and y = b + 4, with room to its left that the glyph
            // does not reach.
            look.zone = Wm::Zone::None;
            look.hovered = Wm::Part::Close;
            Surface hover = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(hover.PixelAt(X + b + 6 + 1, Y + b + 4 + 12) == Rgb(colors.bad));
            look.hovered = Wm::Part::Minimize;
            hover = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(hover.PixelAt(X + b + 38 + 1, Y + b + 4 + 12) ==
                  Rgb(high_contrast ? colors.text : colors.line));
            look.hovered = Wm::Part::None;
            look.pressed = Wm::Part::Maximize;
            hover = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(hover.PixelAt(X + b + 70 + 1, Y + b + 4 + 12) ==
                  Rgb(high_contrast ? colors.text : colors.line));
            // The right layout puts the window menu first and Close last.
            look.pressed = Wm::Part::None;
            look.hovered = Wm::Part::Close;
            look.style = Desktop::StyleOf(colors, Wm::ButtonLayout::Right);
            hover = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(hover.PixelAt(X + 262 - b - 30 + 1, Y + b + 4 + 12) == Rgb(colors.bad));
            look.hovered = Wm::Part::Menu;
            hover = RenderWindow(look, X, Y, 400, 260, colors.desk);
            CHECK(hover.PixelAt(X + b + 6 + 1, Y + b + 4 + 12) ==
                  Rgb(high_contrast ? colors.text : colors.line));
        }
    }
}

TEST_CASE("the client's buffer covers the content, the frame fills what it leaves bare",
          "[decoration]")
{
    Setup();
    const UI::Theme& colors = UI::BaseTheme(UI::ThemeId::Dusk);
    FrameLook look = MakeLook(0, 262, 142, true, Wm::Zone::None, Wm::ButtonLayout::Left, "");
    // Content (1, 33, 260, 108).
    Surface small(100, 40);
    small.Fill(0xFF0000);
    look.buffer = {100, 40};
    Surface picture = RenderWindow(look, 40, 30, 400, 260, colors.desk, &small);
    CHECK(picture.PixelAt(40 + 1 + 50, 30 + 33 + 20) == 0xFF0000);
    CHECK(picture.PixelAt(40 + 1 + 100, 30 + 33 + 20) == Rgb(colors.surface));
    CHECK(picture.PixelAt(40 + 1 + 50, 30 + 33 + 40) == Rgb(colors.surface));
    // A buffer larger than the content is cut to it.
    Surface large(400, 300);
    large.Fill(0x00FF00);
    look.buffer = {400, 300};
    picture = RenderWindow(look, 40, 30, 400, 260, colors.desk, &large);
    CHECK(picture.PixelAt(40 + 1, 30 + 33 + 54) == 0x00FF00);
    CHECK(picture.PixelAt(40 + 260, 30 + 33 + 54) == 0x00FF00);
    CHECK(picture.PixelAt(40 + 261, 30 + 33 + 54) != 0x00FF00);
    CHECK(picture.PixelAt(40 + 100, 30 + 141) != 0x00FF00);
    // The content's bottom corners are rounded, and the frame shows through them.
    CHECK(picture.PixelAt(40 + 1, 30 + 140) != 0x00FF00);
    CHECK(picture.PixelAt(40 + 5, 30 + 139) == 0x00FF00);
}

TEST_CASE("shadows fall where the design puts them", "[decoration]")
{
    Setup();
    constexpr int32_t X = 80;
    constexpr int32_t Y = 60;
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        const UI::Theme& colors = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
        const uint32_t desk = Rgb(colors.desk);
        auto shadowed = [&](bool focused, int32_t dx, int32_t dy)
        {
            const Surface picture = RenderWindow(MakeLook(theme, 262, 142, focused), X, Y, 460, 320,
                                                 colors.desk);
            return picture.PixelAt(X + dx, Y + dy) != desk;
        };
        INFO("theme " << ThemeSlugs[theme]);
        if (theme >= 6)
        {
            CHECK_FALSE(shadowed(true, 131, 150));
            CHECK_FALSE(shadowed(false, 131, 144));
            continue;
        }
        // Unfocused (2, 6): just below and above the frame, but not far from it.
        CHECK(shadowed(false, 131, 144));
        CHECK(shadowed(false, 131, -2));
        CHECK_FALSE(shadowed(false, 131, 142 + 2 + 20));
        CHECK_FALSE(shadowed(false, 131, -30));
        // Focused (10, 26): much further down than up.
        CHECK(shadowed(true, 131, 142 + 10 + 20));
        CHECK_FALSE(shadowed(true, 131, 142 + 10 + 26 + 20));
        CHECK(shadowed(true, 131, -2));
        CHECK_FALSE(shadowed(true, 131, -26));
        CHECK(shadowed(true, -10, 70));
        CHECK_FALSE(shadowed(true, -40, 70));
    }
}

namespace
{

Rectangle InkBounds(const Surface& with, const Surface& without, const Rectangle& area)
{
    int32_t left = INT32_MAX;
    int32_t top = INT32_MAX;
    int32_t right = INT32_MIN;
    int32_t bottom = INT32_MIN;
    for (int32_t y = 0; y < with.Height(); ++y)
    {
        for (int32_t x = 0; x < with.Width(); ++x)
        {
            if (with.PixelAt(x, y) != without.PixelAt(x, y))
            {
                left = std::min(left, x);
                top = std::min(top, y);
                right = std::max(right, x + 1);
                bottom = std::max(bottom, y + 1);
            }
        }
    }
    (void)area;
    if (left == INT32_MAX)
    {
        return {0, 0, 0, 0};
    }
    return {left, top, right - left, bottom - top};
}

} // namespace

TEST_CASE("a title is centred, or left-aligned with the right layout, and clipped with an "
          "ellipsis",
          "[decoration]")
{
    Setup();
    constexpr int32_t X = 20;
    constexpr int32_t Y = 20;
    for (const uint32_t theme : {0U, 3U, 6U})
    {
        const UI::Theme& colors = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
        for (const Wm::ButtonLayout layout : {Wm::ButtonLayout::Left, Wm::ButtonLayout::Right})
        {
            FrameLook look = MakeLook(theme, 562, 142, true, Wm::Zone::None, layout, "");
            const Rectangle text = Wm::TitleTextRect(look.frame, look.style);
            const Surface empty = RenderWindow(look, X, Y, 620, 220, colors.desk);
            look.title = "Files";
            const Surface short_title = RenderWindow(look, X, Y, 620, 220, colors.desk);
            const Rectangle ink = InkBounds(short_title, empty, text);
            REQUIRE(ink.width > 0);
            // Inside the text box, the box's own left edge or its middle.
            CHECK(ink.x >= X + text.x);
            CHECK(ink.x + ink.width <= X + text.x + text.width);
            CHECK(ink.y >= Y + text.y);
            CHECK(ink.y + ink.height <= Y + text.y + 16 + 4);
            const int32_t middle = ink.x + ink.width / 2;
            if (layout == Wm::ButtonLayout::Left)
            {
                CHECK(std::abs(middle - (X + text.x + text.width / 2)) <= 3);
            }
            else
            {
                CHECK(ink.x <= X + text.x + 3);
            }

            // A title longer than the room: ink up to the box's far end (the ellipsis), none
            // beyond it, whichever layout.
            look.title = std::string(80, 'W');
            const Surface long_title = RenderWindow(look, X, Y, 620, 220, colors.desk);
            const Rectangle long_ink = InkBounds(long_title, empty, text);
            CHECK(long_ink.x >= X + text.x);
            CHECK(long_ink.x + long_ink.width <= X + text.x + text.width);
            CHECK(long_ink.x + long_ink.width > X + text.x + text.width - 20);
            CHECK(long_ink.x <= X + text.x + 3);
            // The same title cut to what fits plus an ellipsis would not reach as far: the
            // ellipsis is drawn after whole letters, not mid-letter at the edge.
            look.title = "W";
            CHECK(InkBounds(RenderWindow(look, X, Y, 620, 220, colors.desk), empty, text).width <
                  long_ink.width);
        }
    }
}

TEST_CASE("hostile titles stay inside the title box and do not crash", "[decoration]")
{
    Setup();
    std::string wide;
    for (int i = 0; i < 21; ++i)
    {
        wide += "\xEF\xBC\xB7"; // U+FF37, 63 bytes
    }
    const std::string nul("ab\0cd", 5);
    const std::string titles[] = {
        "\x01\x02\n\t\x1b[31m\x7f",
        "\xff\xfe\xc0\xaf\xe2\x82",
        wide,
        std::string(127, 'W'),
        std::string(127, '.'),
        nul,
        "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd8\xb9\xd9\x84\xd9\x8a\xd9\x83\xd9\x85",
        "\xF0\x9F\x98\x80 \xF0\x9F\x98\x80",
        "",
        " ",
    };
    for (const uint32_t theme : {0U, 7U})
    {
        const UI::Theme& colors = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
        for (const Wm::ButtonLayout layout : {Wm::ButtonLayout::Left, Wm::ButtonLayout::Right})
        {
            for (const int32_t width : {140, 262, 300, 562})
            {
                FrameLook look = MakeLook(theme, width, 142, true, Wm::Zone::None, layout, "");
                const Rectangle text = Wm::TitleTextRect(look.frame, look.style);
                const Surface empty = RenderWindow(look, 20, 20, 620, 220, colors.desk);
                for (const std::string& title : titles)
                {
                    look.title = title;
                    const Surface picture = RenderWindow(look, 20, 20, 620, 220, colors.desk);
                    const Rectangle ink = InkBounds(picture, empty, text);
                    if (ink.width > 0)
                    {
                        CHECK(text.width > 0);
                        CHECK(ink.x >= 20 + text.x);
                        CHECK(ink.x + ink.width <= 20 + text.x + text.width);
                        CHECK(ink.y >= 20);
                        CHECK(ink.y + ink.height <= 20 + 33);
                    }
                }
            }
        }
    }
}

TEST_CASE("the smallest frame, and a smaller one, are drawn without leaving the node",
          "[decoration]")
{
    Setup();
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        for (const Wm::Size size : {Wm::Size{140, 35}, Wm::Size{142, 37}, Wm::Size{50, 20},
                                    Wm::Size{1, 1}, Wm::Size{0, 0}, Wm::Size{3, 600}})
        {
            for (const bool focused : {false, true})
            {
                FrameLook look = MakeLook(theme, size.width, size.height, focused);
                look.hovered = Wm::Part::Menu;
                const Rectangle sr = Desktop::ShadowRectangle(look);
                Surface picture = RenderWindow(look, 30, 30, 260, 240, UI::BaseTheme(UI::ThemeId::Ink).desk);
                CHECK(picture.Width() == 260);
                (void)sr;
                const Desktop::FramePainter frame(look);
                Surface target = MakeTarget(Graphics::PixelFormat::PremultipliedArgb,
                                            std::max(0, size.width) + 2 * Margin,
                                            std::max(0, size.height) + 2 * Margin, 4);
                if (size.width > 0 && size.height > 0)
                {
                    const Surface before = target;
                    Graphics::Canvas canvas(target);
                    canvas.Translate(Margin, Margin);
                    frame.Paint(canvas);
                    for (int32_t y = 0; y < target.Height(); ++y)
                    {
                        for (int32_t x = 0; x < target.Width(); ++x)
                        {
                            const bool inside = x >= Margin && x < Margin + size.width &&
                                                y >= Margin && y < Margin + size.height;
                            if (!inside)
                            {
                                REQUIRE(target.PixelAt(x, y) == before.PixelAt(x, y));
                            }
                        }
                    }
                }
            }
        }
    }
    // At the smallest width the four buttons fit side by side and the title has no room.
    const FrameLook smallest = MakeLook(0, 140, 35, true);
    CHECK(Wm::TitleTextRect(smallest.frame, smallest.style).width <= 0);
}

namespace
{

struct Cell
{
    Wm::Size size;
    bool focused;
    Wm::Zone zone;
    Wm::ButtonLayout layout;
    Wm::Part hovered;
    Wm::Part pressed;
    const char* title;
    Wm::Size buffer;
};

constexpr Wm::Size Normal{330, 100};
constexpr Wm::Size Bare{-1, -1};

const Cell Cells[] = {
    // The left layout: focused, unfocused, each button hovered.
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::Close, Wm::Part::None,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::Minimize, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::Maximize, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::Menu, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::Maximize,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::Title, Wm::Part::None,
     "System Settings", Bare},
    // Snapped: square, Restore in Max, the shadow kept.
    {Normal, true, Wm::Zone::Max, Wm::ButtonLayout::Left, Wm::Part::Maximize, Wm::Part::None,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::Left, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    // The right layout.
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::Close, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::Menu, Wm::Part::None,
     "System Settings", Bare},
    {Normal, true, Wm::Zone::Max, Wm::ButtonLayout::Right, Wm::Part::None, Wm::Part::None,
     "System Settings", Bare},
    {Normal, false, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::Minimize, Wm::Part::None,
     "System Settings", Bare},
    // A title longer than the bar (an ellipsis), the smallest frame, and buffers that do not
    // match the content.
    {{340, 100}, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "A title that is much longer than the bar has room for", Bare},
    {{300, 100}, false, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::None, Wm::Part::None,
     "A title that is much longer than the bar has room for", Bare},
    {{140, 35}, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "Tiny", Bare},
    {{140, 35}, false, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::Close, Wm::Part::None,
     "Tiny", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "Buffer too small", {120, 40}},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "Buffer too large", {600, 300}},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Left, Wm::Part::None, Wm::Part::None,
     "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xff\x01 \xF0\x9F\x98\x80", Bare},
    {Normal, true, Wm::Zone::None, Wm::ButtonLayout::Right, Wm::Part::None, Wm::Part::None, "",
     Bare},
};

constexpr int32_t Columns = 4;
constexpr int32_t PitchX = 380;
constexpr int32_t PitchY = 150;
constexpr uint32_t ContentColor = 0x3D78B0;

Surface RenderSheet(uint32_t theme)
{
    const UI::Theme& colors = UI::BaseTheme(static_cast<UI::ThemeId>(theme));
    const int32_t count = static_cast<int32_t>(sizeof(Cells) / sizeof(Cells[0]));
    const int32_t rows = (count + Columns - 1) / Columns;
    Surface target(Columns * PitchX, rows * PitchY);
    Scene scene;
    scene.SetOutput(target.Width(), target.Height());
    Surface background(target.Width(), target.Height());
    background.Fill(colors.desk & Graphics::ColorMask);
    scene.SetSource(scene.Add(Desktop::Layer::Background), &background);
    std::vector<std::unique_ptr<WindowDecoration>> decorations;
    std::vector<std::unique_ptr<Surface>> contents;
    for (int32_t index = 0; index < count; ++index)
    {
        const Cell& cell = Cells[index];
        FrameLook look = MakeLook(theme, cell.size.width, cell.size.height, cell.focused,
                                  cell.zone, cell.layout, cell.title);
        look.hovered = cell.hovered;
        look.pressed = cell.pressed;
        const Rectangle content = Wm::ContentRect(look.frame, look.style);
        const Surface* source = nullptr;
        // A cell without a buffer size gets one the size of its content, in blue; it is the
        // frame's own `surface` that fills what is left bare.
        const Wm::Size buffer = cell.buffer.width < 0 ? Wm::Size{std::max(1, content.width / 2), std::max(1, content.height / 2)}
                                                       : cell.buffer;
        contents.push_back(std::make_unique<Surface>(std::max(1, buffer.width), std::max(1, buffer.height)));
        contents.back()->Fill(ContentColor);
        look.buffer = buffer;
        source = contents.back().get();
        DecorationNodes nodes;
        nodes.shadow = scene.Add(Desktop::Layer::Normal);
        nodes.frame = scene.Add(Desktop::Layer::Normal);
        nodes.content = scene.Add(Desktop::Layer::Normal);
        decorations.push_back(std::make_unique<WindowDecoration>());
        decorations.back()->Apply(scene, nodes, 40 + (index % Columns) * PitchX,
                                  20 + (index / Columns) * PitchY, look, source);
    }
    scene.Paint(&target);
    return target;
}

// A sheet per theme, pinned by checksum after the pictures were looked at (all eight, high
// contrast included).
// FEATHEROS_UI_DUMP=dir writes them as PNGs, and one that differs from its pin is written there
// or to the temporary folder.
constexpr uint32_t SheetPins[UI::ThemeCount] = {0xf7076e92, 0xe2ad6a62, 0x471c674c, 0xe0bbd5dc, 0x6e7cb02f, 0x937d1b50, 0xc5774c29, 0x736983e7};

} // namespace

TEST_CASE("decoration sheets in every theme", "[decoration]")
{
    Setup();
    const char* dump = std::getenv("FEATHEROS_UI_DUMP");
    for (uint32_t theme = 0; theme < UI::ThemeCount; ++theme)
    {
        const Surface sheet = RenderSheet(theme);
        const uint32_t actual = sheet.Checksum();
        const std::filesystem::path directory =
            dump != nullptr && dump[0] != '\0'
                ? std::filesystem::path(dump)
                : std::filesystem::temp_directory_path() / "featheros-ui-sheets";
        const std::filesystem::path path =
            directory / (std::string("window-frame-") + ThemeSlugs[theme] + ".png");
        if (dump != nullptr || actual != SheetPins[theme])
        {
            UITest::WritePng(path, sheet);
        }
        std::ostringstream message;
        message << "sheet window-frame in theme " << ThemeSlugs[theme] << ": checksum 0x"
                << std::hex << std::setw(8) << std::setfill('0') << actual << ", pinned 0x"
                << std::setw(8) << SheetPins[theme] << ", picture " << path.string();
        INFO(message.str());
        CHECK(actual == SheetPins[theme]);
    }
}

TEST_CASE("a scene painted by damage equals one painted whole, with decorated windows",
          "[decoration]")
{
    Setup();
    struct Window
    {
        WindowDecoration decoration;
        DecorationNodes nodes;
        Surface source{1, 1};
        FrameLook look;
        int32_t x = 0;
        int32_t y = 0;
        bool has_source = true;
    };
    constexpr int32_t Width = 640;
    constexpr int32_t Height = 420;
    const char* const titles[] = {"One", "", "A title that does not fit in the bar at all, no",
                                  "\xff\xfe"};
    std::mt19937 random(21);
    std::vector<std::unique_ptr<Window>> windows;
    auto apply = [](Scene& scene, Window& w)
    {
        w.decoration.Apply(scene, w.nodes, w.x, w.y, w.look, w.has_source ? &w.source : nullptr);
    };
    auto randomize = [&](Window& w)
    {
        const uint32_t themes[] = {0, 0, 6, 7};
        const uint32_t theme = themes[random() % 4];
        w.look = MakeLook(theme, 140 + static_cast<int32_t>(random() % 260),
                          35 + static_cast<int32_t>(random() % 160), random() % 2 == 0,
                          random() % 4 == 0 ? Wm::Zone::Left : Wm::Zone::None,
                          random() % 2 == 0 ? Wm::ButtonLayout::Left : Wm::ButtonLayout::Right,
                          titles[random() % 4]);
        const Wm::Part parts[] = {Wm::Part::None, Wm::Part::Close, Wm::Part::Minimize,
                                  Wm::Part::Maximize, Wm::Part::Menu};
        w.look.hovered = parts[random() % 5];
        const Rectangle content = Wm::ContentRect(w.look.frame, w.look.style);
        const int32_t bw = std::max(1, static_cast<int32_t>(random() % (content.width + 40)));
        const int32_t bh = std::max(1, static_cast<int32_t>(random() % (content.height + 40)));
        w.source = Surface(bw, bh);
        w.source.Fill(random() & Graphics::ColorMask);
        w.has_source = random() % 5 != 0;
        w.look.buffer = w.has_source ? Wm::Size{bw, bh} : Wm::Size{0, 0};
        w.x = static_cast<int32_t>(random() % 500) - 40;
        w.y = static_cast<int32_t>(random() % 360) - 20;
    };

    Surface target(Width, Height);
    Surface background(Width, Height);
    background.Fill(0x203040);
    Scene scene;
    scene.SetOutput(Width, Height);
    scene.SetSource(scene.Add(Desktop::Layer::Background), &background);
    for (int i = 0; i < 4; ++i)
    {
        auto w = std::make_unique<Window>();
        w->nodes.shadow = scene.Add(Desktop::Layer::Normal);
        w->nodes.frame = scene.Add(Desktop::Layer::Normal);
        w->nodes.content = scene.Add(Desktop::Layer::Normal);
        randomize(*w);
        apply(scene, *w);
        windows.push_back(std::move(w));
    }
    scene.Paint(&target);
    // A scene made whole again from what the windows are now, stacked in `windows` order.
    auto expected_picture = [&]()
    {
        Scene fresh;
        fresh.SetOutput(Width, Height);
        fresh.SetSource(fresh.Add(Desktop::Layer::Background), &background);
        std::vector<std::unique_ptr<WindowDecoration>> copies;
        for (const auto& w : windows)
        {
            DecorationNodes nodes;
            nodes.shadow = fresh.Add(Desktop::Layer::Normal);
            nodes.frame = fresh.Add(Desktop::Layer::Normal);
            nodes.content = fresh.Add(Desktop::Layer::Normal);
            copies.push_back(std::make_unique<WindowDecoration>());
            copies.back()->Apply(fresh, nodes, w->x, w->y, w->look,
                                 w->has_source ? &w->source : nullptr);
        }
        Surface picture(Width, Height);
        fresh.Paint(&picture);
        return picture;
    };
    auto same_as_whole = [&]()
    {
        const Surface expected = expected_picture();
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                if (target.PixelAt(x, y) != expected.PixelAt(x, y))
                {
                    INFO("pixel " << x << "," << y);
                    CHECK(target.PixelAt(x, y) == expected.PixelAt(x, y));
                    return false;
                }
            }
        }
        return true;
    };
    for (int step = 0; step < 150; ++step)
    {
        const size_t chosen = random() % windows.size();
        Window& w = *windows[chosen];
        bool raised = false;
        switch (random() % 5)
        {
        case 0:
            w.x = static_cast<int32_t>(random() % 500) - 40;
            w.y = static_cast<int32_t>(random() % 360) - 20;
            break;
        case 1:
            w.look.focused = !w.look.focused;
            break;
        case 2:
            w.look.hovered = static_cast<Wm::Part>(random() % 2 == 0 ? 0 : 3 + random() % 4);
            break;
        case 3:
            // What a click on a window does: it goes to the top, and may take the focus.
            WindowDecoration::Raise(scene, w.nodes);
            w.look.focused = true;
            raised = true;
            break;
        default:
            randomize(w);
            break;
        }
        apply(scene, w);
        scene.Paint(&target);
        if (raised)
        {
            std::rotate(windows.begin() + static_cast<std::ptrdiff_t>(chosen),
                        windows.begin() + static_cast<std::ptrdiff_t>(chosen) + 1,
                        windows.end());
        }
        if (step % 10 == 9)
        {
            REQUIRE(same_as_whole());
        }
    }
    CHECK(same_as_whole());
}

TEST_CASE("a scene file round-trips through the parser and the printer", "[decoration]")
{
    Desktop::SceneFile file;
    file.theme = UI::ThemeId::ContrastLight;
    file.accent = UI::AccentId::Teal;
    file.has_theme = true;
    file.buttons = Wm::ButtonLayout::Right;
    file.reserve = {28, 0, 62, 0};
    file.workspace = 2;
    file.has_pointer = true;
    file.pointer_x = 100;
    file.pointer_y = -4;
    file.pointer_name = "grab";
    Desktop::SceneWindow a;
    a.id = 7;
    a.frame = {24, 40, 762, 542};
    a.zone = Wm::Zone::TopLeft;
    a.workspace = 2;
    a.focused = true;
    a.hovered = Wm::Part::Close;
    a.pressed = Wm::Part::Maximize;
    a.has_fill = true;
    a.fill = 0x3D78B0;
    a.has_buffer = true;
    a.buffer = {100, 50};
    a.argb = true;
    a.app = "settings";
    a.title = "System Settings \\ \x01 \xff";
    file.windows.push_back(a);
    Desktop::SceneWindow b;
    b.id = 9;
    b.frame = {-5, 0, 140, 35};
    b.minimized = true;
    b.app = "-";
    file.windows.push_back(b);
    Desktop::SceneWindow c;
    c.id = 10;
    c.app = "two words";
    c.title = "";
    file.windows.push_back(c);
    file.has_menu = true;
    file.menu = {7, 120, -4, 5, 31, 9, true};
    file.has_preview = true;
    file.preview = {512, -28, 512, 339};

    const std::string text = Desktop::FormatSceneFile(file);
    Desktop::SceneFile parsed;
    std::string error;
    REQUIRE(Desktop::ParseSceneFile(text, &parsed, &error));
    CHECK(Desktop::FormatSceneFile(parsed) == text);
    REQUIRE(parsed.windows.size() == 3);
    CHECK(parsed.theme == UI::ThemeId::ContrastLight);
    CHECK(parsed.accent == UI::AccentId::Teal);
    CHECK(parsed.buttons == Wm::ButtonLayout::Right);
    CHECK(parsed.reserve == Wm::Reserved{28, 0, 62, 0});
    CHECK(parsed.workspace == 2);
    CHECK(parsed.pointer_name == "grab");
    CHECK(parsed.pointer_y == -4);
    REQUIRE(parsed.has_menu);
    CHECK(parsed.menu.window == 7);
    CHECK(parsed.menu.x == 120);
    CHECK(parsed.menu.y == -4);
    CHECK(parsed.menu.selected == 5);
    CHECK(parsed.menu.scroll == 31);
    CHECK(parsed.menu.workspaces == 9);
    CHECK(parsed.menu.force_quit);
    CHECK(text.find("menu 7 120,-4 5 31 9 forcequit\n") != std::string::npos);
    REQUIRE(parsed.has_preview);
    CHECK(parsed.preview.x == 512);
    CHECK(parsed.preview.y == -28);
    CHECK(parsed.preview.width == 512);
    CHECK(parsed.preview.height == 339);
    CHECK(text.find("preview 512,-28,512,339\n") != std::string::npos);
    file.has_preview = false;
    CHECK(Desktop::FormatSceneFile(file).find("preview") == std::string::npos);
    CHECK(parsed.windows[0].title == a.title);
    CHECK(parsed.windows[0].app == "settings");
    CHECK(parsed.windows[0].zone == Wm::Zone::TopLeft);
    CHECK(parsed.windows[0].hovered == Wm::Part::Close);
    CHECK(parsed.windows[0].pressed == Wm::Part::Maximize);
    CHECK(parsed.windows[0].fill == 0x3D78B0);
    CHECK(parsed.windows[0].buffer.width == 100);
    CHECK(parsed.windows[0].argb);
    CHECK_FALSE(parsed.windows[1].argb);
    CHECK(parsed.windows[1].app == "-");
    CHECK(parsed.windows[1].minimized);
    CHECK(parsed.windows[2].app == "two words");
    CHECK(text.find('\x01') == std::string::npos);
    CHECK(text.find("frame 7 24,40,762,542 tl 2 focused,hover=close,press=max,fill=3d78b0,"
                    "buffer=100x50,argb settings System Settings \\x5c \\x01 \xff") != std::string::npos);
}

TEST_CASE("a scene file is read leniently where it can be and refused where it cannot",
          "[decoration]")
{
    Desktop::SceneFile file;
    std::string error;
    REQUIRE(Desktop::ParseSceneFile(
        "# a comment\n\ntheme dusk\r\nframe 1 0,0,200,100 none 1 - - \nframe 2 5,5,200,100 max 1 "
        "focused files Title with spaces\n",
        &file, &error));
    REQUIRE(file.windows.size() == 2);
    CHECK(file.windows[0].title.empty());
    CHECK(file.windows[1].title == "Title with spaces");
    CHECK(file.has_theme);
    // A window line without a trailing space has no title.
    REQUIRE(Desktop::ParseSceneFile("frame 3 0,0,200,100 none 1 - app", &file, &error));
    CHECK(file.windows[0].app == "app");
    CHECK(file.windows[0].title.empty());
    CHECK(file.windows.size() == 1);

    const char* const bad[] = {
        "unknown line",
        "theme nosuchtheme",
        "theme dusk blue extra",
        "buttons middle",
        "reserve 1,2,3",
        "reserve 1,2,3,-4",
        "workspace 0",
        "workspace 10",
        "pointer 1",
        "pointer a,b",
        "frame",
        "frame 0 0,0,10,10 none 1 - - t",
        "frame 1 0,0,10 none 1 - - t",
        "frame 1 0,0,10,10 sideways 1 - - t",
        "frame 1 0,0,10,10 none 0 - - t",
        "frame 1 0,0,10,10 none 1 bogus - t",
        "frame 1 0,0,10,10 none 1 hover=nowhere - t",
        "frame 1 0,0,10,10 none 1 fill=12345 - t",
        "frame 1 0,0,10,10 none 1 buffer=1 - t",
        "frame 1 0,0,10,10 none 1 argb=1 - t",
        "frame 1 0,0,100000,10 none 1 - - t",
        "frame 1 0,0,10,10 none 1 - - bad\\q",
        "frame 1 0,0,10,10 none 1 - - bad\\x4",
        "frame 1 0,0,10,10 none 1 - - 0123456789012345678901234567890123456789012345678901234567"
        "890123456789012345678901234567890123456789012345678901234567890123456789",
        "frame 1 0,0,10,10 none 1 - - a\nframe 1 0,0,10,10 none 1 - - b",
        "frame 99999999999999999999 0,0,10,10 none 1 - - t",
        "menu 1 0,0 0 0 4 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 0 4",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0 0 0 4 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 0 0 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 0 10 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 -2 0 4 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 -1 4 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 0 4 forcequi",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 2 0,0 0 0 4 -",
        "frame 1 0,0,10,10 none 1 - - t\nmenu 1 0,0 0 0 4 -\nmenu 1 0,0 0 0 4 -",
        "preview 1,2,3",
        "preview 1,2,3,4,5",
        "preview a,2,3,4",
        "preview 1,2,-3,4",
        "preview 1,2,3,100000",
        "preview 0,0,10,10\npreview 0,0,10,10",
    };
    for (const char* text : bad)
    {
        Desktop::SceneFile untouched = file;
        INFO(text);
        CHECK_FALSE(Desktop::ParseSceneFile(text, &untouched, &error));
        CHECK(error.find("line") == 0);
        CHECK(untouched.windows.size() == file.windows.size());
    }
    std::string many;
    for (int i = 1; i <= 257; ++i)
    {
        many += "frame " + std::to_string(i) + " 0,0,10,10 none 1 - - t\n";
    }
    CHECK_FALSE(Desktop::ParseSceneFile(many, &file, &error));
    CHECK(error == "line 257: too many windows");
    CHECK_FALSE(Desktop::ParseSceneFile(std::string(Desktop::SceneFile::MaximumTextBytes + 1, '#'),
                                        &file, &error));
    CHECK(Desktop::ParseSceneFile("", &file, nullptr));
    CHECK(file.windows.empty());
    CHECK_FALSE(Desktop::ParseSceneFile("nope", &file, nullptr));
}

TEST_CASE("zone and part names round-trip", "[decoration]")
{
    for (int zone = 0; zone <= static_cast<int>(Wm::Zone::BottomRight); ++zone)
    {
        Wm::Zone parsed = Wm::Zone::Max;
        REQUIRE(Desktop::ParseZone(Desktop::ZoneName(static_cast<Wm::Zone>(zone)), &parsed));
        CHECK(parsed == static_cast<Wm::Zone>(zone));
    }
    for (int part = 0; part <= static_cast<int>(Wm::Part::SouthWest); ++part)
    {
        Wm::Part parsed = Wm::Part::Close;
        REQUIRE(Desktop::ParsePart(Desktop::PartName(static_cast<Wm::Part>(part)), &parsed));
        CHECK(parsed == static_cast<Wm::Part>(part));
    }
    Wm::Zone zone;
    Wm::Part part;
    CHECK_FALSE(Desktop::ParseZone("", &zone));
    CHECK_FALSE(Desktop::ParsePart("Close", &part));
    CHECK(std::string(Desktop::ZoneName(static_cast<Wm::Zone>(99))) == "none");
    CHECK(std::string(Desktop::PartName(static_cast<Wm::Part>(99))) == "none");
}

TEST_CASE("a scene file lists the shell's layers and refuses the ones it cannot read",
          "[decoration]")
{
    Desktop::SceneFile file;
    Desktop::SceneLayer bar;
    bar.id = 4;
    bar.kind = Desktop::Wire::LayerBar;
    bar.buffer = {0, 0, 1024, 28};
    bar.box = {0, 0, 1024, 28};
    bar.exclusive = 28;
    file.layers.push_back(bar);
    Desktop::SceneLayer modal;
    modal.id = 9;
    modal.kind = Desktop::Wire::LayerModal;
    modal.buffer = {300, 200, 424, 368};
    modal.box = {312, 212, 400, 344};
    modal.flags = Desktop::Wire::LayerDismissable | Desktop::Wire::LayerScrim |
                  Desktop::Wire::LayerHidesInViews | Desktop::Wire::LayerNoInput;
    modal.scrim = 0x66000000;
    modal.keyboard = 2;
    file.layers.push_back(modal);

    const std::string text = Desktop::FormatSceneFile(file);
    CHECK(text.find("layer 4 bar 0,0,1024,28 0,0,1024,28 exclusive=28\n") != std::string::npos);
    CHECK(text.find("layer 9 modal 300,200,424,368 312,212,400,344 "
                    "dismissable,noinput,hides,scrim=66000000,keyboard=2\n") != std::string::npos);
    Desktop::SceneFile parsed;
    std::string error;
    REQUIRE(Desktop::ParseSceneFile(text, &parsed, &error));
    CHECK(Desktop::FormatSceneFile(parsed) == text);
    REQUIRE(parsed.layers.size() == 2);
    CHECK(parsed.layers[0].exclusive == 28);
    CHECK(parsed.layers[1].scrim == 0x66000000U);
    CHECK(parsed.layers[1].box.width == 400);
    CHECK((parsed.layers[1].flags & Desktop::Wire::LayerScrim) != 0);

    const char* const bad[] = {
        "layer",
        "layer 1 bar 0,0,10,10 0,0,10,10",
        "layer 0 bar 0,0,10,10 0,0,10,10 -",
        "layer 1 floor 0,0,10,10 0,0,10,10 -",
        "layer 1 bar 0,0,10 0,0,10,10 -",
        "layer 1 bar 0,0,10,10 0,0,10,-1 -",
        "layer 1 bar 0,0,10,10 0,0,10,10 sideways",
        "layer 1 bar 0,0,10,10 0,0,10,10 scrim=1234567",
        "layer 1 bar 0,0,10,10 0,0,10,10 scrim=1234567g",
        "layer 1 bar 0,0,10,10 0,0,10,10 keyboard=3",
        "layer 1 bar 0,0,10,10 0,0,10,10 exclusive=257",
        "layer 1 bar 0,0,10,10 0,0,10,10 -\nlayer 1 dock 0,0,10,10 0,0,10,10 -",
    };
    for (const char* line : bad)
    {
        Desktop::SceneFile untouched = parsed;
        INFO(line);
        CHECK_FALSE(Desktop::ParseSceneFile(line, &untouched, &error));
        CHECK(untouched.layers.size() == parsed.layers.size());
    }
    std::string many;
    for (int i = 1; i <= 17; ++i)
    {
        many += "layer " + std::to_string(i) + " dock 0,0,10,10 0,0,10,10 -\n";
    }
    CHECK_FALSE(Desktop::ParseSceneFile(many, &file, &error));
    CHECK(error == "line 17: too many layers");
}

TEST_CASE("the frame's radii, border and title bar at 200%", "[decoration]")
{
    FrameLook look = MakeLook(0, 262, 142, true);
    look.style = Desktop::StyleOf(look.theme, Wm::ButtonLayout::Left, 2000);
    CHECK(look.style.scale == 2000);
    CHECK(Desktop::OuterRadius(look) == 12);
    CHECK(Desktop::InnerRadius(look) == 10);
    CHECK(Wm::TitleBarRect(look.frame, look.style).height ==
          2 * Wm::TitleBarRect(look.frame, Desktop::StyleOf(look.theme, look.style.layout)).height);
}
