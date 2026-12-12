#ifndef FEATHEROS_USER_UI_KEYMAP_H
#define FEATHEROS_USER_UI_KEYMAP_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::UI
{

// The layout every key of this process types with (Keymap::LayoutUs and so on); the compositor
// announces it with the theme. Changing it drops a pending dead key.
void SetKeyboardLayout(uint8_t layout);
uint8_t KeyboardLayout();

// The character a key types on the current layout, from its Linux key code and the Modifier mask:
// Shift picks the upper row, AltGr the third level, Caps Lock swaps the case of letter pairs, and
// Control, Alt and Super are ignored (the caller decides whether a key with them types). The
// keypad's digits, operators and point always type those, as if Num Lock were on. 0 for any key
// that types nothing: Enter, Tab, Backspace, Escape, function, arrow, modifier and dead keys.
char32_t KeyToCodePoint(uint16_t code, uint8_t modifiers);

// What a key press types, with the dead key waiting from the press before (one per process): up
// to two code points, none for a dead key that waits. Keys that type nothing keep the wait.
size_t KeyToText(uint16_t code, uint8_t modifiers, char32_t (&out)[2]);

} // namespace FeatherOS::UI

#endif
