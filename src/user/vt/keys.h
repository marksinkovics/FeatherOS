#ifndef FEATHEROS_VT_KEYS_H
#define FEATHEROS_VT_KEYS_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Vt
{

constexpr size_t MaximumKeyBytes = 8;

// The bytes a terminal sends for a key press: `code` is a Linux key code and `modifiers` the
// toolkit's mask (UI::Modifier). Enter is a carriage return, Backspace DEL, Shift+Tab ESC [ Z, the
// arrows, Home and End the CSI forms, the others (Insert, Delete, Page Up and Down, F1 to F12) the
// xterm ones; Control with a letter, space or one of [ \ ] ^ _ gives its control byte; Alt puts an
// ESC before. Returns the length, 0 for a key that types text (which arrives as a commit) or is
// not the terminal's (any Super combination).
size_t EncodeKey(uint16_t code, uint8_t modifiers, char (&out)[MaximumKeyBytes]);

} // namespace FeatherOS::Vt

#endif
