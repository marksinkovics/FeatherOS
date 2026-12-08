#ifndef FEATHEROS_USER_UI_CONTROLS_SIMPLE_H
#define FEATHEROS_USER_UI_CONTROLS_SIMPLE_H

#include "../art.h"
#include "../glyph_ids.h"
#include "../text_cache.h"
#include "../widget.h"
#include "label.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// A pill with one line of text, its border and text in the tone (design 1.6): 18 high (a 16 px
// line and a 1 px border), padded 6; the text is cut with an ellipsis when it does not fit. It
// takes no pointer event.
class Badge : public Widget
{
public:
    static constexpr int32_t Height = 18;
    static constexpr int32_t PaddingX = 6;

    explicit Badge(std::string_view text = {}, Tone tone = Tone::Text);

    const std::string& Text() const;
    // Also the widget's accessibility label.
    void SetText(std::string_view text);
    Tone GetTone() const;
    void SetTone(Tone tone);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    void PaintBadge(Graphics::Canvas& canvas, const Theme& theme);

    mutable TextCache m_cache;
    std::string m_text;
    Tone m_tone;
};

// A 1 px line in `line` across the widget's width, or down its height.
class Separator : public Widget
{
public:
    enum class Orientation : uint8_t
    {
        Horizontal,
        Vertical,
    };

    explicit Separator(Orientation orientation = Orientation::Horizontal);

    Orientation GetOrientation() const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    Orientation m_orientation;
};

// One of the art's glyphs in a tone, in the largest square of the widget's bounds, centred. A
// missing art file draws an empty box.
class GlyphView : public Widget
{
public:
    static constexpr int32_t DefaultSize = 16;

    explicit GlyphView(GlyphId glyph, int32_t size = DefaultSize, Tone tone = Tone::Text);

    GlyphId Glyph() const;
    void SetGlyph(GlyphId glyph);
    int32_t PreferredSize() const;
    void SetPreferredSize(int32_t size);
    Tone GetTone() const;
    void SetTone(Tone tone);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    GlyphId m_glyph;
    int32_t m_size;
    Tone m_tone;
};

// An application's tile (DrawAppTile) in the theme's form, in the largest square of the widget's
// bounds, centred.
class AppTileView : public Widget
{
public:
    static constexpr int32_t DefaultSize = 40;

    explicit AppTileView(AppId app, int32_t size = DefaultSize, TileStyle style = TileStyle::Full);

    AppId App() const;
    void SetApp(AppId app);
    int32_t PreferredSize() const;
    void SetPreferredSize(int32_t size);
    TileStyle Style() const;
    void SetStyle(TileStyle style);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    AppId m_app;
    int32_t m_size;
    TileStyle m_style;
};

} // namespace FeatherOS::UI

#endif
