#include "user/vt/keys.h"

#include <string.h>

#include "user/ui/event.h"
#include "user/ui/keymap.h"

namespace FeatherOS::Vt
{

namespace
{

constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyKeypadEnter = 96;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyInsert = 110;
constexpr uint16_t KeyDelete = 111;
constexpr uint16_t KeyF1 = 59;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyF11 = 87;
constexpr uint16_t KeyF12 = 88;

// The numbers of F5 to F12 in `ESC [ n ~`.
constexpr uint8_t FunctionNumbers[] = {15, 17, 18, 19, 20, 21, 23, 24};

size_t Put(char (&out)[MaximumKeyBytes], size_t at, const char* text)
{
    const size_t length = strlen(text);
    memcpy(out + at, text, length);
    return at + length;
}

// What the key sends alone, as text; null when it sends nothing of its own.
const char* Sequence(uint16_t code, bool shift, char (&number)[8])
{
    switch (code)
    {
    case UI::KeyEnter:
    case KeyKeypadEnter:
        return "\r";
    case UI::KeyTab:
        return shift ? "\x1b[Z" : "\t";
    case UI::KeyEscape:
        return "\x1b";
    case KeyBackspace:
        return "\x7f";
    case KeyUp:
        return "\x1b[A";
    case KeyDown:
        return "\x1b[B";
    case KeyRight:
        return "\x1b[C";
    case KeyLeft:
        return "\x1b[D";
    case KeyHome:
        return "\x1b[H";
    case KeyEnd:
        return "\x1b[F";
    case KeyInsert:
        return "\x1b[2~";
    case KeyDelete:
        return "\x1b[3~";
    case KeyPageUp:
        return "\x1b[5~";
    case KeyPageDown:
        return "\x1b[6~";
    default:
        break;
    }
    if (code >= KeyF1 && code <= KeyF1 + 3)
    {
        number[0] = '\x1b';
        number[1] = 'O';
        number[2] = static_cast<char>('P' + (code - KeyF1));
        number[3] = '\0';
        return number;
    }
    uint32_t function = 0;
    if (code > KeyF1 + 3 && code <= KeyF10)
    {
        function = code - KeyF1 - 4;
    }
    else if (code == KeyF11)
    {
        function = 6;
    }
    else if (code == KeyF12)
    {
        function = 7;
    }
    else
    {
        return nullptr;
    }
    number[0] = '\x1b';
    number[1] = '[';
    number[2] = static_cast<char>('0' + FunctionNumbers[function] / 10);
    number[3] = static_cast<char>('0' + FunctionNumbers[function] % 10);
    number[4] = '~';
    number[5] = '\0';
    return number;
}

} // namespace

size_t EncodeKey(uint16_t code, uint8_t modifiers, char (&out)[MaximumKeyBytes])
{
    if ((modifiers & UI::Mask(UI::Modifier::Super)) != 0)
    {
        return 0;
    }
    const bool shift = (modifiers & UI::Mask(UI::Modifier::Shift)) != 0;
    const bool control = (modifiers & UI::Mask(UI::Modifier::Control)) != 0;
    const bool alt = (modifiers & UI::Mask(UI::Modifier::Alt)) != 0;

    char number[8];
    const char* sequence = Sequence(code, shift, number);
    char control_byte = '\0';
    if (sequence == nullptr)
    {
        if (!control)
        {
            return 0;
        }
        const char32_t base = UI::KeyToCodePoint(code, shift ? UI::Mask(UI::Modifier::Shift) : 0);
        if (base >= 'a' && base <= 'z')
        {
            control_byte = static_cast<char>(base - 'a' + 1);
        }
        else if (base >= 'A' && base <= 'Z')
        {
            control_byte = static_cast<char>(base - 'A' + 1);
        }
        else if (base >= '[' && base <= '_')
        {
            control_byte = static_cast<char>(base - '@');
        }
        else if (base != ' ' && base != '@')
        {
            return 0;
        }
    }
    size_t at = 0;
    if (alt)
    {
        out[at++] = '\x1b';
    }
    if (sequence == nullptr)
    {
        // A NUL is the one control byte that cannot go through a C string.
        out[at++] = control_byte;
        return at;
    }
    return Put(out, at, sequence);
}

} // namespace FeatherOS::Vt
