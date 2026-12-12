#ifndef FEATHEROS_USER_SCREENSHOT_NOTE_H
#define FEATHEROS_USER_SCREENSHOT_NOTE_H

#include "user/desktop/wire/messages.h"

#include <stdint.h>
#include <string>
#include <string_view>

namespace FeatherOS::Screenshot
{

// The only places a screenshot can go (docs/design/screenshot.md I19).
enum class Folder : uint8_t
{
    Screenshots,
    Pictures,
    Documents,
    Home,
};

struct Note
{
    Desktop::Wire::Capture what = {};
    Folder folder = Folder::Screenshots;
};

// The PLACE of `to=PLACE`, also the value of the setting `screenshot.folder`.
const char* FolderName(Folder folder);
// False, and `folder` untouched, for any other name.
bool FolderNamed(std::string_view name, Folder* folder);

// `screen`, `rect X Y W H` or `window ID [noshadow]`, then an optional `to=PLACE`. An empty note is
// the screen. False for anything else; an unknown PLACE is the default folder.
bool ParseNote(std::string_view text, Note* note);

// Empty when `home` is not an absolute path.
std::string FolderPath(std::string_view home, Folder folder);

// Exactly what the saver names a file: "Screenshot YYYY-MM-DD at HH.MM.SS.png", with " (2)" to
// " (99)" before ".png" for a second one. The name comes from a client, so it is checked, not
// trusted.
bool IsScreenshotName(std::string_view name);

} // namespace FeatherOS::Screenshot

#endif
