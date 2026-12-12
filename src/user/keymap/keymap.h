#ifndef FEATHEROS_USER_KEYMAP_KEYMAP_H
#define FEATHEROS_USER_KEYMAP_KEYMAP_H

#include <stddef.h>
#include <stdint.h>

// Keyboard layouts as data: a key code (Linux's, as the kernel reports it) and four levels (plain,
// Shift, third level on Right Alt, Shift and third) give a code point, a dead key or nothing. The
// code never changes with the layout; only the text does. Pure, allocation-free, shared by the
// kernel's consoles and the toolkit.
namespace FeatherOS::Keymap
{

constexpr uint8_t LayoutUs = 0;
constexpr uint8_t LayoutGb = 1;
constexpr uint8_t LayoutHu = 2;
constexpr uint8_t LayoutCount = 3;

// An entry with this bit is a dead key; the low bits are its number, 1 to MaxDead.
constexpr uint32_t DeadFlag = 0x80000000U;
constexpr uint32_t MaxDead = 12;

// The layout's two-letter name ("us", "gb", "hu"); US for a number it does not know.
const char* LayoutName(uint8_t layout);
bool FindLayout(const char* text, size_t length, uint8_t* layout);
// Right Alt is a third level there, and no longer Alt.
bool HasThirdLevel(uint8_t layout);

// The entry for a key: a code point, DeadFlag | number, or 0. Caps Lock swaps the first two levels
// when they are a letter pair. Unknown layouts are US; codes from 128 give 0.
uint32_t Lookup(uint8_t layout, uint16_t code, bool shift, bool third, bool caps_lock);

// The accent joined to a letter, or 0 when the pair is not in the table (at most 160 pairs).
char32_t Compose(uint32_t dead, char32_t letter);
// The accent alone, what a dead key types before a space or a letter it cannot join.
char32_t DeadSpacing(uint32_t dead);

// One key press through the layout. `dead` is the pending dead key (0 for none) and is updated.
// Writes up to two code points to `out` and returns how many (a dead key alone gives none; a dead
// key and a letter that does not join give both).
size_t Type(uint8_t layout, uint32_t* dead, uint16_t code, bool shift, bool third, bool caps_lock,
            char32_t (&out)[2]);

} // namespace FeatherOS::Keymap

#endif
