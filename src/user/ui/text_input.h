#ifndef FEATHEROS_USER_UI_TEXT_INPUT_H
#define FEATHEROS_USER_UI_TEXT_INPUT_H

#include "geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::UI
{

// Typed text that is not final: what an input method shows while it composes (design 1.11). The
// offsets are bytes into `text`.
struct Preedit
{
    std::string_view text;
    uint32_t cursor_begin = 0;
    uint32_t cursor_end = 0;
    uint32_t segment_begin = 0;
    uint32_t segment_end = 0;
};

// The longest preedit a buffer takes.
constexpr size_t PreeditLimit = 255;

// What a focused widget tells its host about its text input: why it wants typing and where its
// caret is, in the surface's coordinates once the window has mapped it.
struct TextInputInfo
{
    uint32_t purpose = 0;
    Rectangle caret{0, 0, 0, 0};

    bool operator==(const TextInputInfo& other) const
    {
        return purpose == other.purpose && caret.x == other.caret.x && caret.y == other.caret.y &&
               caret.width == other.caret.width && caret.height == other.caret.height;
    }
};

// Values of TextInputInfo::purpose.
constexpr uint32_t PurposeNormal = 0;
constexpr uint32_t PurposeDigits = 1;
constexpr uint32_t PurposeTerminal = 2;

} // namespace FeatherOS::UI

#endif
