#include "keymap.h"

#include "event.h"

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

} // namespace

char32_t KeyToCodePoint(uint16_t code, uint8_t modifiers)
{
    const bool shift = (modifiers & Mask(Modifier::Shift)) != 0;
    // Rows of the US layout, indexed from each row's first key code.
    static constexpr char number_row[] = "1234567890-=";
    static constexpr char shifted_number_row[] = "!@#$%^&*()_+";
    static constexpr char top_row[] = "qwertyuiop[]";
    static constexpr char shifted_top_row[] = "QWERTYUIOP{}";
    static constexpr char home_row[] = "asdfghjkl;'`";
    static constexpr char shifted_home_row[] = "ASDFGHJKL:\"~";
    static constexpr char bottom_row[] = "\\zxcvbnm,./";
    static constexpr char shifted_bottom_row[] = "|ZXCVBNM<>?";
    char character = '\0';
    if (code >= 2 && code <= 13)
    {
        character = (shift ? shifted_number_row : number_row)[code - 2];
    }
    else if (code >= 16 && code <= 27)
    {
        character = (shift ? shifted_top_row : top_row)[code - 16];
    }
    else if (code >= 30 && code <= 41)
    {
        character = (shift ? shifted_home_row : home_row)[code - 30];
    }
    else if (code >= 43 && code <= 53)
    {
        character = (shift ? shifted_bottom_row : bottom_row)[code - 43];
    }
    else if (code == 57)
    {
        character = ' ';
    }
    else if (code == KeypadAsterisk)
    {
        character = '*';
    }
    else if (code == KeypadSlash)
    {
        character = '/';
    }
    else if (code >= KeypadFirst && code <= KeypadLast)
    {
        character = KeypadCharacters[code - KeypadFirst];
    }
    const bool caps_lock = (modifiers & Mask(Modifier::CapsLock)) != 0;
    if (caps_lock && character >= 'a' && character <= 'z')
    {
        character = static_cast<char>(character - 'a' + 'A');
    }
    else if (caps_lock && character >= 'A' && character <= 'Z')
    {
        character = static_cast<char>(character - 'A' + 'a');
    }
    return static_cast<char32_t>(static_cast<unsigned char>(character));
}

} // namespace FeatherOS::UI
