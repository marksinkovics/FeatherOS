#ifndef FEATHEROS_USER_UITEST_CHORD_H
#define FEATHEROS_USER_UITEST_CHORD_H

#include "user/desktop/wire/messages.h"

#include <stdint.h>

#include <string>
#include <vector>

// The injected input of `uitest` and of the host harness (docs/design/screenshot.md 7.3), so that
// both send the same messages. The events' serials are 0; the sender numbers them.

namespace FeatherOS::UITestCore
{

struct Chord
{
    uint16_t code = 0;
    uint32_t modifiers = 0; // FB_MOD_*
};

constexpr int32_t DragSteps = 8;

// "Tab", "Ctrl+Shift+A", "Super+M". Keys are Tab, Enter, Escape, Space, Backspace, Delete, Home,
// End, Up, Down, Left, Right, A to Z, 0 to 9 and F1 to F12; modifiers are Ctrl, Shift, Alt and
// Super, and the key comes last.
bool ParseChord(const std::string& chord, Chord* parsed);

std::vector<Desktop::Wire::InjectKey> ChordEvents(const Chord& chord);
std::vector<Desktop::Wire::InjectPointer> ClickEvents(int32_t x, int32_t y, bool right, bool twice);
std::vector<Desktop::Wire::InjectPointer> DragEvents(int32_t from_x, int32_t from_y, int32_t to_x,
                                                     int32_t to_y);

} // namespace FeatherOS::UITestCore

#endif
