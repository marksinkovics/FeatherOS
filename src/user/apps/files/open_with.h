#ifndef FEATHEROS_USER_APPS_FILES_OPEN_WITH_H
#define FEATHEROS_USER_APPS_FILES_OPEN_WITH_H

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::FilesApp
{

// How much of a file without an extension is looked at to tell text from anything else.
constexpr size_t HeadBytes = 512;

enum class OpenKind : uint8_t
{
    Text,
    Image,
    None,
};

// D20: `.txt`, `.conf`, `.md` and `.log` (any case) are text; a name without a dot is text when
// `head`, the file's first HeadBytes bytes, is UTF-8 without NUL (a sequence cut by the end of a
// full head is allowed). `.png`, `.bmp`, `.jpg` and `.jpeg` (any case) are images when `head`
// starts with the PNG signature, "BM" or FF D8 FF. Everything else has no app.
OpenKind Classify(std::string_view name, std::string_view head);

const char* NoAppSentence();

} // namespace FeatherOS::FilesApp

#endif
