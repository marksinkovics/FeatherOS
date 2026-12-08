#ifndef FEATHEROS_APPS_TERMINAL_PALETTE_H
#define FEATHEROS_APPS_TERMINAL_PALETTE_H

#include <stdint.h>

#include "user/graphics/color.h"
#include "user/ui/tokens.h"

namespace FeatherOS::Apps::Terminal
{

// The colours of a cell's five-bit codes: 0 is the default, 1 to 16 are in `colours`, the eight
// normal colours (black, red, green, yellow, blue, magenta, cyan, white) and then their bright
// forms.
struct Palette
{
    Graphics::Color background;
    Graphics::Color foreground;
    Graphics::Color cursor;
    Graphics::Color selection;
    Graphics::Color colours[16];

    // The colour code `code` stands for, the foreground or background when it is 0.
    Graphics::Color Foreground(uint32_t code) const;
    Graphics::Color Background(uint32_t code) const;
};

// The theme's own tokens: the text field's `sunken` and `text`, the accent for the cursor and
// the selection, and the colours from the theme's seven named accents (the bright forms mix the
// text colour in, but magenta's is the pink one).
Palette PaletteFor(const UI::Theme& theme);

} // namespace FeatherOS::Apps::Terminal

#endif
