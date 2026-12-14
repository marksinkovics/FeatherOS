#ifndef FEATHEROS_USER_UI_FONTS_H
#define FEATHEROS_USER_UI_FONTS_H

#include "../graphics/font.h"
#include "../text/face.h"
#include "../text/style.h"
#include "tokens.h"

#include <stdint.h>

namespace FeatherOS::UI
{

// The style of a type role at a scale in thousandths (1000 is 100%): the role's line height times
// the scale, then the nearest size not above it that has a font file, the smallest if none is.
// `scale` at or below 0 is 1000.
Text::Style StyleOf(TypeRole role, int32_t scale = 1000);

// The fonts that draw a style: its own file, read from "<directory><family>-<line_px>.ffnt",
// "sans-bold-<line_px>.ffnt" for a bold style whose size has one (else regular), on the
// first use of that file and kept; a file that is missing or malformed gives the console font. A
// line_px without a file is the nearest size not above it, as StyleOf finds it. The reference
// stays valid for the life of the program, also across SetFontDirectory. Callable from any thread.
const Text::FontSet& FontSetOf(const Text::Style& style);

// The font of a type role at `scale`, the first face of FontSetOf(StyleOf(role, scale)).
const Graphics::Font& FontOf(TypeRole role, int32_t scale = 1000);

// The folder the type roles' files are read from, with its trailing slash; the text is copied.
// "/system/fonts/" without a call. A different folder makes every role load again on its next use;
// the same one changes nothing. A null folder, or one over 127 characters, gives the console font
// everywhere.
void SetFontDirectory(const char* directory);

} // namespace FeatherOS::UI

#endif
