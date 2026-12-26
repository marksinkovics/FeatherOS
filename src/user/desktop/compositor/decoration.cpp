#include "user/desktop/compositor/decoration.h"

#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/ui/art.h"
#include "user/ui/fonts.h"

#include <string.h>

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Canvas;
using Graphics::Color;
using Graphics::Rectangle;
using Graphics::Region;

constexpr Color White = 0xFFFFFFFFU;
// The window buttons' glyph is 14 px at (6, 5) in the 26x24 button (`ic(name, 14)` in `.wbtn`), in
// design pixels.
constexpr int32_t GlyphSize = 14;
constexpr int32_t GlyphX = 6;
constexpr int32_t GlyphY = 5;
constexpr uint32_t PercentFocusedBorder = 26;

struct AppName
{
    const char* name;
    UI::AppId app;
};

constexpr Graphics::Color CodeColor = 0xFF5A5FB0;

// The keys of the prototype's APPS.
constexpr AppName AppNames[] = {
    {"files", UI::AppId::Files},
    {"terminal", UI::AppId::Terminal},
    {"notes", UI::AppId::Notes},
    {"calc", UI::AppId::Calculator},
    {"featherfall", UI::AppId::Featherfall},
    {"wickdeep", UI::AppId::Wickdeep},
    {"settings", UI::AppId::Settings},
    {"tasks", UI::AppId::Tasks},
    {"elements", UI::AppId::Elements},
    {"viewer", UI::AppId::Viewer},
    {"screenshot", UI::AppId::Screenshot},
};

int32_t Half(int32_t value)
{
    return value / 2;
}

Rectangle Square(int32_t x, int32_t y, int32_t size)
{
    return {x, y, size, size};
}

// The squares of the frame's four outer corners, in the frame's coordinates.
void AddCornerSquares(Region& region, int32_t width, int32_t height, int32_t radius)
{
    if (radius <= 0)
    {
        return;
    }
    region.Add(Square(0, 0, radius));
    region.Add(Square(width - radius, 0, radius));
    region.Add(Square(0, height - radius, radius));
    region.Add(Square(width - radius, height - radius, radius));
}

} // namespace

bool FrameLook::SameAs(const FrameLook& other) const
{
    return frame == other.frame && buffer == other.buffer && title == other.title &&
           glyph == other.glyph && theme.id == other.theme.id && style == other.style &&
           focused == other.focused && zone == other.zone && hovered == other.hovered &&
           pressed == other.pressed && theme.surface == other.theme.surface &&
           theme.raised == other.theme.raised && theme.sunken == other.theme.sunken &&
           theme.line == other.theme.line && theme.text == other.theme.text &&
           theme.muted == other.theme.muted && theme.accent == other.theme.accent &&
           theme.bad == other.theme.bad && theme.shadow == other.theme.shadow;
}

Wm::FrameStyle StyleOf(const UI::Theme& theme, Wm::ButtonLayout layout, int32_t scale)
{
    Wm::FrameStyle style;
    style.border = theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1;
    style.layout = layout;
    style.scale = scale;
    return style;
}

UI::GlyphId GlyphForApp(const char* app_id)
{
    if (app_id != nullptr && strcmp(app_id, "code") == 0)
    {
        return UI::GlyphId::Code;
    }
    if (app_id != nullptr)
    {
        for (const AppName& entry : AppNames)
        {
            if (strcmp(app_id, entry.name) == 0)
            {
                return UI::MakeAppTile(entry.app, UI::BaseTheme(UI::ThemeId::Dusk)).glyph;
            }
        }
    }
    return UI::GlyphId::Shapes;
}

UI::AppTile TileForApp(const char* app_id, const UI::Theme& theme)
{
    if (app_id != nullptr && strcmp(app_id, "code") == 0)
    {
        UI::AppTile tile = UI::MakeAppTile(UI::AppId::Elements, theme);
        tile.glyph = UI::GlyphId::Code;
        tile.color = CodeColor;
        return tile;
    }
    if (app_id != nullptr)
    {
        for (const AppName& entry : AppNames)
        {
            if (strcmp(app_id, entry.name) == 0)
            {
                return UI::MakeAppTile(entry.app, theme);
            }
        }
    }
    return UI::MakeAppTile(UI::AppId::Elements, theme);
}

int32_t OuterRadius(const FrameLook& look)
{
    if (look.zone != Wm::Zone::None)
    {
        return 0;
    }
    return std::max(0, std::min({Wm::Px(UI::RadiusMedium, look.style.scale), Half(look.frame.width),
                                 Half(look.frame.height)}));
}

int32_t InnerRadius(const FrameLook& look)
{
    return std::max(0, OuterRadius(look) - Wm::BorderOf(look.style));
}

int32_t ContentRadius(const FrameLook& look)
{
    const Rectangle content = Wm::ContentRect(look.frame, look.style);
    return std::max(0, std::min({InnerRadius(look), Half(content.width), content.height}));
}

Color Mix(Color a, Color b, uint32_t percent)
{
    Color result = 0xFF000000U;
    for (const int shift : {0, 8, 16})
    {
        const uint32_t x = (a >> shift) & 0xFFU;
        const uint32_t y = (b >> shift) & 0xFFU;
        result |= ((x * percent + y * (100 - percent) + 50) / 100) << shift;
    }
    return result;
}

Color BorderColor(const FrameLook& look)
{
    const UI::Theme& theme = look.theme;
    if (!look.focused)
    {
        return theme.line;
    }
    return theme.family == UI::Family::HighContrast
               ? theme.accent
               : Mix(theme.text, theme.line, PercentFocusedBorder);
}

Region FrameShape(const FrameLook& look)
{
    const int32_t width = std::max(0, look.frame.width);
    const int32_t height = std::max(0, look.frame.height);
    const Rectangle content = Wm::ContentRect(look.frame, look.style);
    Region shape(Rectangle{0, 0, width, height});
    shape.Subtract(content);
    const int32_t radius = ContentRadius(look);
    if (radius > 0)
    {
        shape.Add(Square(content.x, content.y + content.height - radius, radius));
        shape.Add(Square(content.x + content.width - radius, content.y + content.height - radius,
                         radius));
    }
    Region bare(content);
    bare.Subtract(Rectangle{content.x, content.y, std::max(0, look.buffer.width),
                            std::max(0, look.buffer.height)});
    shape.Add(bare);
    return shape;
}

Region FrameOpaque(const FrameLook& look)
{
    Region opaque = FrameShape(look);
    Region corners;
    AddCornerSquares(corners, look.frame.width, look.frame.height, OuterRadius(look));
    opaque.Subtract(corners);
    return opaque;
}

bool HasShadow(const FrameLook& look)
{
    return (look.theme.shadow >> 24) != 0;
}

namespace
{

constexpr UI::ShadowRole UnfocusedShadow = UI::ShadowRole::WindowUnfocused;
constexpr UI::ShadowRole FocusedShadow = UI::ShadowRole::WindowFocused;

Rectangle ShadowBoundsOf(const FrameLook& look, UI::ShadowRole role)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(role, look.style.scale);
    return Graphics::ShadowBounds({0, 0, look.frame.width, look.frame.height}, spec.offset_y,
                                  spec.blur);
}

} // namespace

Rectangle ShadowRectangle(const FrameLook& look)
{
    Rectangle bounds = ShadowBoundsOf(look, UnfocusedShadow);
    if (look.focused)
    {
        const Rectangle focused = ShadowBoundsOf(look, FocusedShadow);
        const int64_t left = std::min(bounds.x, focused.x);
        const int64_t top = std::min(bounds.y, focused.y);
        const int64_t right = std::max(static_cast<int64_t>(bounds.x) + bounds.width,
                                       static_cast<int64_t>(focused.x) + focused.width);
        const int64_t bottom = std::max(static_cast<int64_t>(bounds.y) + bounds.height,
                                        static_cast<int64_t>(focused.y) + focused.height);
        bounds = {static_cast<int32_t>(left), static_cast<int32_t>(top),
                  static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)};
    }
    return bounds;
}

Region ShadowShape(const FrameLook& look)
{
    const Rectangle bounds = ShadowRectangle(look);
    Region shape(Rectangle{0, 0, bounds.width, bounds.height});
    const int32_t width = std::max(0, look.frame.width);
    const int32_t height = std::max(0, look.frame.height);
    shape.Subtract(Rectangle{-bounds.x, -bounds.y, width, height});
    Region corners;
    AddCornerSquares(corners, width, height, OuterRadius(look));
    corners.Translate(-bounds.x, -bounds.y);
    shape.Add(corners);
    return shape;
}

FramePainter::FramePainter(const FrameLook& look) : m_look(look) {}

void FramePainter::Paint(Canvas& canvas) const
{
    const FrameLook& look = m_look;
    const UI::Theme& theme = look.theme;
    const int32_t width = look.frame.width;
    const int32_t height = look.frame.height;
    if (width <= 0 || height <= 0)
    {
        return;
    }
    // A frame below the title bar's height or the buttons' width must not draw past its node.
    canvas.ClipTo({0, 0, width, height});
    const int32_t inner = InnerRadius(look);
    const Rectangle bar = Wm::TitleBarRect(look.frame, look.style);
    const Rectangle content = Wm::ContentRect(look.frame, look.style);
    const int32_t scale = look.style.scale;
    const int32_t line = Wm::Px(1, scale);

    // The border colour over the whole rounded frame first: the opaque area is then written
    // whatever the target held, and only the outer corner squares blend.
    canvas.FillRoundedRectangle({0, 0, width, height}, OuterRadius(look), BorderColor(look));

    if (bar.width > 0)
    {
        canvas.Save();
        canvas.ClipTo({bar.x, bar.y, bar.width, bar.height - line});
        canvas.FillRoundedRectangle({bar.x, bar.y, bar.width, bar.height - line + inner}, inner,
                                    look.focused ? theme.raised : theme.sunken);
        canvas.Restore();
        canvas.FillRectangle({bar.x, bar.y + bar.height - line, bar.width, line}, theme.line);
    }

    if (content.width > 0 && content.height > 0)
    {
        const int32_t radius = ContentRadius(look);
        canvas.Save();
        canvas.ClipTo(content);
        canvas.FillRoundedRectangle(
            {content.x, content.y - radius, content.width, content.height + radius}, radius,
            theme.surface);
        canvas.Restore();
    }

    if (bar.width <= 0)
    {
        return;
    }
    canvas.Save();
    canvas.ClipTo(bar);
    const Color ink = look.focused ? theme.text : theme.muted;
    const bool high_contrast = theme.family == UI::Family::HighContrast;
    const UI::GlyphId maximize =
        look.zone == Wm::Zone::Max ? UI::GlyphId::Restore : UI::GlyphId::Max;
    const struct
    {
        Wm::Part part;
        UI::GlyphId glyph;
    } buttons[] = {{Wm::Part::Close, UI::GlyphId::Close},
                   {Wm::Part::Minimize, UI::GlyphId::Min},
                   {Wm::Part::Maximize, maximize},
                   {Wm::Part::Menu, look.glyph}};
    for (const auto& button : buttons)
    {
        const Rectangle box = Wm::ButtonRect(button.part, look.frame, look.style);
        Color glyph_color = ink;
        if (look.hovered == button.part || look.pressed == button.part)
        {
            Color fill = theme.line;
            if (button.part == Wm::Part::Close)
            {
                fill = theme.bad;
                glyph_color = White;
            }
            else if (high_contrast)
            {
                // `line` is the colour of `text` there: inverted, as M41's buttons (1.6.1).
                fill = theme.text;
                glyph_color = theme.surface;
            }
            canvas.FillRoundedRectangle(box, Wm::Px(UI::RadiusSmall, scale), fill);
        }
        UI::DrawGlyph(canvas, button.glyph,
                      {box.x + Wm::Px(GlyphX, scale), box.y + Wm::Px(GlyphY, scale),
                       Wm::Px(GlyphSize, scale), Wm::Px(GlyphSize, scale)},
                      glyph_color);
    }
    canvas.Restore();

    const Rectangle text = Wm::TitleTextRect(look.frame, look.style);
    if (text.width > 0)
    {
        const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body, scale);
        const int32_t measured = font.MeasureText(look.title.c_str());
        canvas.Save();
        canvas.ClipTo({text.x, bar.y, text.width, bar.height - line});
        if (look.style.layout == Wm::ButtonLayout::Left && measured <= text.width)
        {
            canvas.DrawText(font, text.x + (text.width - measured) / 2, text.y, look.title.c_str(),
                            ink);
        }
        else
        {
            canvas.DrawTextEllipsis(font, text, look.title.c_str(), ink);
        }
        canvas.Restore();
    }
}

ShadowPainter::ShadowPainter(const FrameLook& look) : m_look(look) {}

void ShadowPainter::Paint(Canvas& canvas) const
{
    const FrameLook& look = m_look;
    if (look.frame.width <= 0 || look.frame.height <= 0 || !HasShadow(look))
    {
        return;
    }
    const Rectangle bounds = ShadowRectangle(look);
    canvas.ClipTo({0, 0, bounds.width, bounds.height});
    const Rectangle box{-bounds.x, -bounds.y, look.frame.width, look.frame.height};
    const UI::ShadowRole roles[] = {FocusedShadow, UnfocusedShadow};
    for (size_t index = look.focused ? 0 : 1; index < 2; ++index)
    {
        const UI::ShadowSpec spec = UI::ShadowSpecAt(roles[index], look.style.scale);
        canvas.DrawNineSlice(UI::ShadowFor(roles[index], look.style.scale),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur),
                             look.theme.shadow, true);
    }
}

WindowDecoration::WindowDecoration() : m_frame(m_look), m_shadow(m_look) {}

const FrameLook& WindowDecoration::Look() const
{
    return m_look;
}

void WindowDecoration::Apply(Scene& scene, const DecorationNodes& nodes, int32_t x, int32_t y,
                             const FrameLook& look, const Graphics::Surface* content)
{
    const bool changed = !m_applied || !m_look.SameAs(look);
    m_look = look;
    m_applied = true;
    const int32_t width = m_look.frame.width;
    const int32_t height = m_look.frame.height;
    if (width <= 0 || height <= 0)
    {
        scene.SetPainter(nodes.shadow, nullptr, 0, 0);
        scene.SetPainter(nodes.frame, nullptr, 0, 0);
        scene.SetSource(nodes.content, nullptr);
        return;
    }

    if (HasShadow(m_look))
    {
        const Rectangle bounds = ShadowRectangle(m_look);
        const Region shape = ShadowShape(m_look);
        scene.SetPainter(nodes.shadow, &m_shadow, bounds.width, bounds.height);
        scene.SetShape(nodes.shadow, &shape);
        scene.SetOpaque(nodes.shadow, Region());
        scene.SetPosition(nodes.shadow, x + bounds.x, y + bounds.y);
        if (changed)
        {
            scene.Damage(nodes.shadow, {0, 0, bounds.width, bounds.height});
        }
    }
    else
    {
        scene.SetPainter(nodes.shadow, nullptr, 0, 0);
    }

    const Region shape = FrameShape(m_look);
    scene.SetPainter(nodes.frame, &m_frame, width, height);
    scene.SetShape(nodes.frame, &shape);
    scene.SetOpaque(nodes.frame, FrameOpaque(m_look));
    scene.SetPosition(nodes.frame, x, y);
    if (changed)
    {
        scene.Damage(nodes.frame, {0, 0, width, height});
    }

    const Rectangle area = Wm::ContentRect(m_look.frame, m_look.style);
    scene.SetSource(nodes.content, content);
    scene.SetPosition(nodes.content, x + area.x, y + area.y);
    scene.SetSourceOffset(nodes.content, 0, 0, area.width, area.height);
    scene.SetBottomRadius(nodes.content, ContentRadius(m_look));
}

void WindowDecoration::Raise(Scene& scene, const DecorationNodes& nodes)
{
    scene.Raise(nodes.shadow);
    scene.Raise(nodes.frame);
    scene.Raise(nodes.content);
}

} // namespace FeatherOS::Desktop
