#ifndef FEATHEROS_USER_DESKTOP_WIRE_GLYPHS_H
#define FEATHEROS_USER_DESKTOP_WIRE_GLYPHS_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Wire
{

// A glyph on the wire (a menu item's icon, a notification's) is a number of its own, 1 to
// GlyphCount; 0 is none. The numbers never change and are never reused: the toolkit's GlyphId
// order may. The toolkit maps a number to its drawing by GlyphName.
constexpr uint32_t GlyphCount = 47;

bool ValidGlyph(uint32_t glyph);

// The drawing's name without its "glyph." prefix, or nullptr for 0 and numbers past GlyphCount.
const char* GlyphName(uint32_t glyph);

// The number of the glyph with exactly this name, or 0.
uint32_t GlyphByName(const char* name, size_t length);

} // namespace FeatherOS::Desktop::Wire

#endif
