#include "user/desktop/wire/glyphs.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

constexpr const char* Names[GlyphCount] = {
    "folder", "term",     "sliders",  "pulse",     "note",  "calc",    "blocks",  "lamp",
    "shapes", "search",   "wifi",     "sound",     "batt",  "bell",    "power",   "lock",
    "moon",   "restart",  "logout",   "info",      "close", "min",     "max",     "restore",
    "back",   "monitor",  "key",      "mouse",     "disk",  "user",    "clock",   "net",
    "dock",   "barx",     "wall",     "grid",      "gear",  "up",      "home",    "trash",
    "file",   "plus",     "check",    "trashfull", "arrow", "warning", "error",   "picture",
    "eject",  "palette",  "share",    "camera",    "bolt",  "plug",    "forward", "code",
    "git",    "bookmark", "chevdown",
};

} // namespace

bool ValidGlyph(uint32_t glyph)
{
    return glyph <= GlyphCount;
}

const char* GlyphName(uint32_t glyph)
{
    return glyph >= 1 && glyph <= GlyphCount ? Names[glyph - 1] : nullptr;
}

uint32_t GlyphByName(const char* name, size_t length)
{
    for (uint32_t index = 0; index < GlyphCount; ++index)
    {
        size_t at = 0;
        while (at < length && Names[index][at] != 0 && Names[index][at] == name[at])
        {
            ++at;
        }
        if (at == length && Names[index][at] == 0)
        {
            return index + 1;
        }
    }
    return 0;
}

} // namespace FeatherOS::Desktop::Wire
