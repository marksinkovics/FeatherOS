#ifndef FEATHEROS_USER_UI_FONTS_H
#define FEATHEROS_USER_UI_FONTS_H

#include "../graphics/font.h"
#include "tokens.h"

namespace FeatherOS::UI
{

// The font of a type role, read from "<directory><FontName(role)>.ffnt" on the first use of that
// role and kept; a file that is missing or malformed gives the console font. The reference stays
// valid for the life of the program, also across SetFontDirectory. Callable from any thread.
const Graphics::Font& FontOf(TypeRole role);

// The folder the type roles' files are read from, with its trailing slash; the text is copied.
// "/system/fonts/" without a call. A different folder makes every role load again on its next use;
// the same one changes nothing. A null folder, or one over 127 characters, gives the console font
// everywhere.
void SetFontDirectory(const char* directory);

} // namespace FeatherOS::UI

#endif
