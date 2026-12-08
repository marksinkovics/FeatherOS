#include "simple.h"

#include "../fade.h"
#include "../fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

int32_t ClampSize(int32_t size)
{
    return std::clamp(size, 0, Graphics::MaximumDimension);
}

Rectangle Square(const Rectangle& bounds)
{
    const int32_t side = std::min(bounds.width, bounds.height);
    return {(bounds.width - side) / 2, (bounds.height - side) / 2, side, side};
}

// Every one of these controls fades the same way when disabled. The std::function is made only
// then, so an enabled control allocates nothing.
template <typename Paint>
void PaintOrFade(const Widget& widget, Graphics::Canvas& canvas, const Paint& paint)
{
    if (!Faded(widget))
    {
        paint(canvas);
        return;
    }
    const Rectangle bounds = widget.Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity, paint);
}

} // namespace

Badge::Badge(std::string_view text, Tone tone) : m_text(text), m_tone(tone)
{
    SetRole(Role::Badge);
    SetLabel(m_text);
}

const std::string& Badge::Text() const
{
    return m_text;
}

void Badge::SetText(std::string_view text)
{
    if (m_text != text)
    {
        m_text.assign(text);
        SetLabel(m_text);
        Invalidate();
        InvalidateLayout();
    }
}

Tone Badge::GetTone() const
{
    return m_tone;
}

void Badge::SetTone(Tone tone)
{
    if (m_tone != tone)
    {
        m_tone = tone;
        Invalidate();
    }
}

bool Badge::StateAffectsPaint() const
{
    return false;
}

Size Badge::Measure(int32_t available_width)
{
    const int64_t width = static_cast<int64_t>(m_cache.Width(m_text, TextStyle(TypeRole::Body))) +
                          int64_t{2} * (Px(PaddingX) + Px(1));
    const int32_t wanted = Saturate(width);
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width), Px(Height)};
}

void Badge::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    PaintOrFade(*this, canvas,
                [&](Graphics::Canvas& target) { PaintBadge(target, context.theme); });
}

void Badge::PaintBadge(Graphics::Canvas& canvas, const Theme& theme)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    const Graphics::Color color = ToneColor(theme, m_tone);
    const int32_t height = Px(Height);
    const Rectangle box{0, 0, Bounds().width, height};
    const int32_t left = Px(PaddingX) + Px(1);
    const int32_t line = FontSetOf(style).LineHeight();
    const int32_t width = std::max(0, box.width - 2 * left);
    canvas.DrawLayout(m_cache.Line(m_text, style, width), {left, (height - line) / 2, width, line},
                      color);
    canvas.StrokeRoundedRectangle(box, height / 2, Px(1), color);
}

Separator::Separator(Orientation orientation) : m_orientation(orientation)
{
    SetRole(Role::Separator);
}

Separator::Orientation Separator::GetOrientation() const
{
    return m_orientation;
}

bool Separator::StateAffectsPaint() const
{
    return false;
}

Size Separator::Measure(int32_t available_width)
{
    if (m_orientation == Orientation::Horizontal)
    {
        return {available_width == Unbounded ? 0 : available_width, Px(1)};
    }
    return {Px(1), 0};
}

void Separator::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const Rectangle line = m_orientation == Orientation::Horizontal
                               ? Rectangle{0, 0, bounds.width, Px(1)}
                               : Rectangle{0, 0, Px(1), bounds.height};
    PaintOrFade(*this, canvas,
                [&](Graphics::Canvas& target) { target.FillRectangle(line, context.theme.line); });
}

GlyphView::GlyphView(GlyphId glyph, int32_t size, Tone tone)
    : m_glyph(glyph), m_size(ClampSize(size)), m_tone(tone)
{
    SetRole(Role::Image);
}

GlyphId GlyphView::Glyph() const
{
    return m_glyph;
}

void GlyphView::SetGlyph(GlyphId glyph)
{
    if (m_glyph != glyph)
    {
        m_glyph = glyph;
        Invalidate();
    }
}

int32_t GlyphView::PreferredSize() const
{
    return m_size;
}

void GlyphView::SetPreferredSize(int32_t size)
{
    size = ClampSize(size);
    if (m_size != size)
    {
        m_size = size;
        Invalidate();
        InvalidateLayout();
    }
}

Tone GlyphView::GetTone() const
{
    return m_tone;
}

void GlyphView::SetTone(Tone tone)
{
    if (m_tone != tone)
    {
        m_tone = tone;
        Invalidate();
    }
}

bool GlyphView::StateAffectsPaint() const
{
    return false;
}

Size GlyphView::Measure(int32_t)
{
    const int32_t side = ClampSize(Px(m_size));
    return {side, side};
}

void GlyphView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle square = Square({0, 0, Bounds().width, Bounds().height});
    PaintOrFade(*this, canvas, [&](Graphics::Canvas& target)
                { DrawGlyph(target, m_glyph, square, ToneColor(context.theme, m_tone)); });
}

AppTileView::AppTileView(AppId app, int32_t size, TileStyle style)
    : m_app(app), m_size(ClampSize(size)), m_style(style)
{
    SetRole(Role::Image);
}

AppId AppTileView::App() const
{
    return m_app;
}

void AppTileView::SetApp(AppId app)
{
    if (m_app != app)
    {
        m_app = app;
        Invalidate();
    }
}

int32_t AppTileView::PreferredSize() const
{
    return m_size;
}

void AppTileView::SetPreferredSize(int32_t size)
{
    size = ClampSize(size);
    if (m_size != size)
    {
        m_size = size;
        Invalidate();
        InvalidateLayout();
    }
}

TileStyle AppTileView::Style() const
{
    return m_style;
}

void AppTileView::SetStyle(TileStyle style)
{
    if (m_style != style)
    {
        m_style = style;
        Invalidate();
    }
}

bool AppTileView::StateAffectsPaint() const
{
    return false;
}

Size AppTileView::Measure(int32_t)
{
    const int32_t side = ClampSize(Px(m_size));
    return {side, side};
}

void AppTileView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle square = Square({0, 0, Bounds().width, Bounds().height});
    PaintOrFade(
        *this, canvas, [&](Graphics::Canvas& target)
        { DrawAppTile(target, square, MakeAppTile(m_app, context.theme), m_style, Scale()); });
}

} // namespace FeatherOS::UI
