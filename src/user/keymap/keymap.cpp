#include "keymap.h"

namespace FeatherOS::Keymap
{
namespace
{

constexpr uint32_t Dead(uint32_t number)
{
    return DeadFlag | number;
}

constexpr uint32_t Acute = 1;
constexpr uint32_t Grave = 2;
constexpr uint32_t Diaeresis = 3;
constexpr uint32_t Circumflex = 4;
constexpr uint32_t Tilde = 5;
constexpr uint32_t Caron = 6;
constexpr uint32_t Breve = 7;
constexpr uint32_t Ring = 8;
constexpr uint32_t Ogonek = 9;
constexpr uint32_t Dot = 10;
constexpr uint32_t DoubleAcute = 11;
constexpr uint32_t Cedilla = 12;

struct Row
{
    uint16_t code;
    uint32_t levels[4];
};

constexpr Row GbRows[] = {
    {3, {'2', '"', 0, 0}},        {4, {'3', 0xA3, 0, 0}},       {5, {'4', '$', 0x20AC, 0}},
    {40, {'\'', '@', 0, 0}},      {41, {'`', 0xAC, 0xA6, 0}},   {43, {'#', '~', 0, 0}},
    {86, {'\\', '|', 0, 0}},      {18, {'e', 'E', 0xE9, 0xC9}}, {22, {'u', 'U', 0xFA, 0xDA}},
    {23, {'i', 'I', 0xED, 0xCD}}, {24, {'o', 'O', 0xF3, 0xD3}}, {30, {'a', 'A', 0xE1, 0xC1}},
};

constexpr Row HuRows[] = {
    {2, {'1', '\'', '~', 0}},
    {3, {'2', '"', Dead(Caron), 0}},
    {4, {'3', '+', Dead(Circumflex), 0}},
    {5, {'4', '!', Dead(Breve), 0}},
    {6, {'5', '%', Dead(Ring), 0}},
    {7, {'6', '/', Dead(Ogonek), 0}},
    {8, {'7', '=', '`', 0}},
    {9, {'8', '(', Dead(Dot), 0}},
    {10, {'9', ')', Dead(Acute), 0}},
    {11, {0xF6, 0xD6, Dead(DoubleAcute), 0}},
    {12, {0xFC, 0xDC, Dead(Diaeresis), 0}},
    {13, {0xF3, 0xD3, Dead(Cedilla), 0}},
    {16, {'q', 'Q', '\\', 0}},
    {17, {'w', 'W', '|', 0}},
    {18, {'e', 'E', 0, 0}},
    {19, {'r', 'R', 0, 0}},
    {20, {'t', 'T', 0, 0}},
    {21, {'z', 'Z', 0, 0}},
    {22, {'u', 'U', 0x20AC, 0}},
    {23, {'i', 'I', 0, 0}},
    {24, {'o', 'O', 0, 0}},
    {25, {'p', 'P', 0, 0}},
    {26, {0x151, 0x150, 0xF7, 0}},
    {27, {0xFA, 0xDA, 0xD7, 0}},
    {30, {'a', 'A', 0xE4, 0xC4}},
    {31, {'s', 'S', 0, 0}},
    {32, {'d', 'D', 0x111, 0x110}},
    {33, {'f', 'F', '[', 0}},
    {34, {'g', 'G', ']', 0}},
    {35, {'h', 'H', 0, 0}},
    {36, {'j', 'J', 0, 0}},
    {37, {'k', 'K', 0x142, 0x141}},
    {38, {'l', 'L', 0, 0}},
    {39, {0xE9, 0xC9, '$', 0}},
    {40, {0xE1, 0xC1, 0xDF, 0}},
    {41, {'0', 0xA7, 0, 0}},
    {43, {0x171, 0x170, 0xA4, 0}},
    {44, {'y', 'Y', 0, 0}},
    {45, {'x', 'X', '#', 0}},
    {46, {'c', 'C', '&', 0}},
    {47, {'v', 'V', '@', 0}},
    {48, {'b', 'B', '{', 0}},
    {49, {'n', 'N', '}', 0}},
    {50, {'m', 'M', 0, 0}},
    {51, {',', '?', ';', 0}},
    {52, {'.', ':', '>', 0}},
    {53, {'-', '_', '*', 0}},
    {86, {0xED, 0xCD, '<', '>'}},
};

// The US rows, indexed from each row's first key code.
constexpr char NumberRow[] = "1234567890-=";
constexpr char ShiftedNumberRow[] = "!@#$%^&*()_+";
constexpr char TopRow[] = "qwertyuiop[]";
constexpr char ShiftedTopRow[] = "QWERTYUIOP{}";
constexpr char HomeRow[] = "asdfghjkl;'`";
constexpr char ShiftedHomeRow[] = "ASDFGHJKL:\"~";
constexpr char BottomRow[] = "\\zxcvbnm,./";
constexpr char ShiftedBottomRow[] = "|ZXCVBNM<>?";

uint32_t UsEntry(uint16_t code, bool shift)
{
    char character = '\0';
    if (code >= 2 && code <= 13)
    {
        character = (shift ? ShiftedNumberRow : NumberRow)[code - 2];
    }
    else if (code >= 16 && code <= 27)
    {
        character = (shift ? ShiftedTopRow : TopRow)[code - 16];
    }
    else if (code >= 30 && code <= 41)
    {
        character = (shift ? ShiftedHomeRow : HomeRow)[code - 30];
    }
    else if (code >= 43 && code <= 53)
    {
        character = (shift ? ShiftedBottomRow : BottomRow)[code - 43];
    }
    else if (code == 57)
    {
        character = ' ';
    }
    return static_cast<uint32_t>(static_cast<unsigned char>(character));
}

template <size_t N> const Row* Find(const Row (&rows)[N], uint16_t code)
{
    for (const Row& row : rows)
    {
        if (row.code == code)
        {
            return &row;
        }
    }
    return nullptr;
}

const Row* RowOf(uint8_t layout, uint16_t code)
{
    switch (layout)
    {
    case LayoutGb:
        return Find(GbRows, code);
    case LayoutHu:
        return Find(HuRows, code);
    default:
        return nullptr;
    }
}

uint32_t ToUpper(uint32_t point)
{
    if (point >= 'a' && point <= 'z')
    {
        return point - 0x20;
    }
    if (point >= 0xE0 && point <= 0xFE && point != 0xF7)
    {
        return point - 0x20;
    }
    if ((point == 0x151 || point == 0x171))
    {
        return point - 1;
    }
    return point;
}

bool LetterPair(uint32_t plain, uint32_t shifted)
{
    return plain != shifted && ToUpper(plain) == shifted;
}

struct Pair
{
    uint8_t dead;
    char32_t letter;
    char32_t result;
};

constexpr Pair Pairs[] = {
    {Acute, 'a', 0xE1},        {Acute, 'e', 0xE9},        {Acute, 'i', 0xED},
    {Acute, 'o', 0xF3},        {Acute, 'u', 0xFA},        {Acute, 'y', 0xFD},
    {Acute, 'A', 0xC1},        {Acute, 'E', 0xC9},        {Acute, 'I', 0xCD},
    {Acute, 'O', 0xD3},        {Acute, 'U', 0xDA},        {Acute, 'Y', 0xDD},
    {Grave, 'a', 0xE0},        {Grave, 'e', 0xE8},        {Grave, 'i', 0xEC},
    {Grave, 'o', 0xF2},        {Grave, 'u', 0xF9},        {Grave, 'A', 0xC0},
    {Grave, 'E', 0xC8},        {Grave, 'I', 0xCC},        {Grave, 'O', 0xD2},
    {Grave, 'U', 0xD9},        {Diaeresis, 'a', 0xE4},    {Diaeresis, 'e', 0xEB},
    {Diaeresis, 'i', 0xEF},    {Diaeresis, 'o', 0xF6},    {Diaeresis, 'u', 0xFC},
    {Diaeresis, 'y', 0xFF},    {Diaeresis, 'A', 0xC4},    {Diaeresis, 'E', 0xCB},
    {Diaeresis, 'I', 0xCF},    {Diaeresis, 'O', 0xD6},    {Diaeresis, 'U', 0xDC},
    {Diaeresis, 'Y', 0x178},   {Circumflex, 'a', 0xE2},   {Circumflex, 'e', 0xEA},
    {Circumflex, 'i', 0xEE},   {Circumflex, 'o', 0xF4},   {Circumflex, 'u', 0xFB},
    {Circumflex, 'A', 0xC2},   {Circumflex, 'E', 0xCA},   {Circumflex, 'I', 0xCE},
    {Circumflex, 'O', 0xD4},   {Circumflex, 'U', 0xDB},   {Tilde, 'a', 0xE3},
    {Tilde, 'n', 0xF1},        {Tilde, 'o', 0xF5},        {Tilde, 'A', 0xC3},
    {Tilde, 'N', 0xD1},        {Tilde, 'O', 0xD5},        {Caron, 'c', 0x10D},
    {Caron, 's', 0x161},       {Caron, 'z', 0x17E},       {Caron, 'e', 0x11B},
    {Caron, 'r', 0x159},       {Caron, 'n', 0x148},       {Caron, 'd', 0x10F},
    {Caron, 't', 0x165},       {Caron, 'C', 0x10C},       {Caron, 'S', 0x160},
    {Caron, 'Z', 0x17D},       {Caron, 'E', 0x11A},       {Caron, 'R', 0x158},
    {Caron, 'N', 0x147},       {Caron, 'D', 0x10E},       {Caron, 'T', 0x164},
    {Breve, 'a', 0x103},       {Breve, 'A', 0x102},       {Breve, 'g', 0x11F},
    {Breve, 'G', 0x11E},       {Ring, 'a', 0xE5},         {Ring, 'A', 0xC5},
    {Ring, 'u', 0x16F},        {Ring, 'U', 0x16E},        {Ogonek, 'a', 0x105},
    {Ogonek, 'A', 0x104},      {Ogonek, 'e', 0x119},      {Ogonek, 'E', 0x118},
    {Dot, 'z', 0x17C},         {Dot, 'Z', 0x17B},         {Dot, 'e', 0x117},
    {Dot, 'E', 0x116},         {DoubleAcute, 'o', 0x151}, {DoubleAcute, 'O', 0x150},
    {DoubleAcute, 'u', 0x171}, {DoubleAcute, 'U', 0x170}, {Cedilla, 'c', 0xE7},
    {Cedilla, 'C', 0xC7},      {Cedilla, 's', 0x15F},     {Cedilla, 'S', 0x15E},
};
static_assert(sizeof(Pairs) / sizeof(Pairs[0]) <= 160);

constexpr char32_t Spacing[MaxDead + 1] = {0,     0xB4, '`',   0xA8,  '^',   '~', 0x2C7,
                                           0x2D8, 0xB0, 0x2DB, 0x2D9, 0x2DD, 0xB8};

} // namespace

const char* LayoutName(uint8_t layout)
{
    switch (layout)
    {
    case LayoutGb:
        return "gb";
    case LayoutHu:
        return "hu";
    default:
        return "us";
    }
}

bool FindLayout(const char* text, size_t length, uint8_t* layout)
{
    if (text == nullptr || length != 2)
    {
        return false;
    }
    for (uint8_t candidate = 0; candidate < LayoutCount; ++candidate)
    {
        const char* name = LayoutName(candidate);
        if (text[0] == name[0] && text[1] == name[1])
        {
            *layout = candidate;
            return true;
        }
    }
    return false;
}

bool HasThirdLevel(uint8_t layout)
{
    return layout == LayoutGb || layout == LayoutHu;
}

uint32_t Lookup(uint8_t layout, uint16_t code, bool shift, bool third, bool caps_lock)
{
    if (code >= 128)
    {
        return 0;
    }
    const Row* row = RowOf(layout, code);
    uint32_t plain = row != nullptr ? row->levels[0] : UsEntry(code, false);
    uint32_t shifted = row != nullptr ? row->levels[1] : UsEntry(code, true);
    if (caps_lock && !third && LetterPair(plain, shifted))
    {
        shift = !shift;
    }
    if (third)
    {
        return row != nullptr ? row->levels[shift ? 3 : 2] : 0;
    }
    return shift ? shifted : plain;
}

char32_t Compose(uint32_t dead, char32_t letter)
{
    for (const Pair& pair : Pairs)
    {
        if (pair.dead == dead && pair.letter == letter)
        {
            return pair.result;
        }
    }
    return 0;
}

char32_t DeadSpacing(uint32_t dead)
{
    return dead >= 1 && dead <= MaxDead ? Spacing[dead] : 0;
}

size_t Type(uint8_t layout, uint32_t* dead, uint16_t code, bool shift, bool third, bool caps_lock,
            char32_t (&out)[2])
{
    const uint32_t entry = Lookup(layout, code, shift, third, caps_lock);
    if (entry == 0)
    {
        return 0;
    }
    const uint32_t pending = *dead;
    if ((entry & DeadFlag) != 0)
    {
        const uint32_t number = entry & ~DeadFlag;
        if (pending == 0)
        {
            *dead = number;
            return 0;
        }
        out[0] = DeadSpacing(pending);
        *dead = pending == number ? 0 : number;
        return 1;
    }
    *dead = 0;
    if (pending == 0)
    {
        out[0] = entry;
        return 1;
    }
    const char32_t joined = Compose(pending, entry);
    if (joined != 0)
    {
        out[0] = joined;
        return 1;
    }
    out[0] = DeadSpacing(pending);
    if (entry == ' ')
    {
        return 1;
    }
    out[1] = entry;
    return 2;
}

} // namespace FeatherOS::Keymap
