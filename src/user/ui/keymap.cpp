#include "keymap.h"

#include "event.h"

#include "user/keymap/keymap.h"

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeypadAsterisk = 55;
constexpr uint16_t KeypadSlash = 98;
constexpr uint16_t KeypadFirst = 71;
constexpr uint16_t KeypadLast = 83;

// The keypad block, codes 71 to 83 (74 and 78 are the minus and plus keys).
constexpr char KeypadCharacters[] = {'7', '8', '9', '-', '4', '5', '6',
                                     '+', '1', '2', '3', '0', '.'};

bool IsKeypad(uint16_t code)
{
    return code == KeypadAsterisk || code == KeypadSlash ||
           (code >= KeypadFirst && code <= KeypadLast);
}

char32_t KeypadPoint(uint16_t code)
{
    if (code == KeypadAsterisk)
    {
        return '*';
    }
    if (code == KeypadSlash)
    {
        return '/';
    }
    return static_cast<unsigned char>(KeypadCharacters[code - KeypadFirst]);
}

constinit uint8_t g_layout = Keymap::LayoutUs;
constinit uint32_t g_dead = 0;

bool Third(uint8_t modifiers)
{
    return (modifiers & Mask(Modifier::AltGr)) != 0 && Keymap::HasThirdLevel(g_layout);
}

} // namespace

void SetKeyboardLayout(uint8_t layout)
{
    const uint8_t chosen = layout < Keymap::LayoutCount ? layout : Keymap::LayoutUs;
    if (chosen != g_layout)
    {
        g_dead = 0;
    }
    g_layout = chosen;
}

uint8_t KeyboardLayout()
{
    return g_layout;
}

char32_t KeyToCodePoint(uint16_t code, uint8_t modifiers)
{
    if (IsKeypad(code))
    {
        return KeypadPoint(code);
    }
    const uint32_t entry =
        Keymap::Lookup(g_layout, code, (modifiers & Mask(Modifier::Shift)) != 0, Third(modifiers),
                       (modifiers & Mask(Modifier::CapsLock)) != 0);
    return (entry & Keymap::DeadFlag) != 0 ? 0 : static_cast<char32_t>(entry);
}

size_t KeyToText(uint16_t code, uint8_t modifiers, char32_t (&out)[2])
{
    if (IsKeypad(code))
    {
        out[0] = KeypadPoint(code);
        return 1;
    }
    return Keymap::Type(g_layout, &g_dead, code, (modifiers & Mask(Modifier::Shift)) != 0,
                        Third(modifiers), (modifiers & Mask(Modifier::CapsLock)) != 0, out);
}

} // namespace FeatherOS::UI
