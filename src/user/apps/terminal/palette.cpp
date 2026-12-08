#include "user/apps/terminal/palette.h"

namespace FeatherOS::Apps::Terminal
{

namespace
{

uint32_t Channel(Graphics::Color color, uint32_t shift)
{
    return (color >> shift) & 0xFFU;
}

Graphics::Color Mix(Graphics::Color top, Graphics::Color under, uint32_t percent)
{
    uint32_t result = 0xFF000000U;
    for (uint32_t shift = 0; shift < 24; shift += 8)
    {
        const uint32_t channel =
            (Channel(top, shift) * percent + Channel(under, shift) * (100 - percent) + 50) / 100;
        result |= channel << shift;
    }
    return result;
}

constexpr uint32_t BrightPercent = 30;

} // namespace

Graphics::Color Palette::Foreground(uint32_t code) const
{
    return code == 0 || code > 16 ? foreground : colours[code - 1];
}

Graphics::Color Palette::Background(uint32_t code) const
{
    return code == 0 || code > 16 ? background : colours[code - 1];
}

Palette PaletteFor(const UI::Theme& theme)
{
    using UI::AccentId;
    Palette palette;
    palette.background = theme.sunken;
    palette.foreground = theme.text;
    palette.cursor = theme.accent;
    palette.selection = theme.accent_soft;
    const Graphics::Color hues[8] = {
        Mix(theme.text, theme.sunken, 25),
        UI::WithAccent(theme, AccentId::Coral).accent,
        UI::WithAccent(theme, AccentId::Green).accent,
        UI::WithAccent(theme, AccentId::Amber).accent,
        UI::WithAccent(theme, AccentId::Blue).accent,
        UI::WithAccent(theme, AccentId::Violet).accent,
        UI::WithAccent(theme, AccentId::Teal).accent,
        theme.muted,
    };
    for (uint32_t index = 0; index < 8; ++index)
    {
        palette.colours[index] = hues[index];
        palette.colours[index + 8] = Mix(theme.text, hues[index], BrightPercent);
    }
    palette.colours[13] = UI::WithAccent(theme, AccentId::Pink).accent;
    palette.colours[15] = theme.text;
    return palette;
}

} // namespace FeatherOS::Apps::Terminal
