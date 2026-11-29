#ifndef FEATHEROS_USER_UI_KEYMAP_H
#define FEATHEROS_USER_UI_KEYMAP_H

#include <stdint.h>

namespace FeatherOS::UI
{

// The character a key types on a US keyboard, from its Linux key code and the Modifier mask: Shift
// picks the upper row, Caps Lock swaps the case of letters only, and Control, Alt and Super are
// ignored (the caller decides whether a key with them types). The keypad's digits, operators and
// point always type those, as if Num Lock were on. 0 for any key that types nothing: Enter, Tab,
// Backspace, Escape, function, arrow and modifier keys.
char32_t KeyToCodePoint(uint16_t code, uint8_t modifiers);

} // namespace FeatherOS::UI

#endif
