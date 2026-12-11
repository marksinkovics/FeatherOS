#include "user/uitest/chord.h"

#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"

#include <stdlib.h>
#include <string.h>

#include <utility>

namespace FeatherOS::UITestCore
{

namespace
{

namespace W = FeatherOS::Desktop::Wire;

struct Modifier
{
    const char* name;
    uint32_t bit;
    uint16_t code;
};

// The order they are pressed in.
constexpr Modifier Modifiers[] = {{"Super", FB_MOD_SUPER, KEY_LEFTMETA},
                                  {"Ctrl", FB_MOD_CONTROL, KEY_LEFTCTRL},
                                  {"Alt", FB_MOD_ALT, KEY_LEFTALT},
                                  {"Shift", FB_MOD_SHIFT, KEY_LEFTSHIFT}};

bool CodeOfKey(const std::string& word, uint16_t* code)
{
    static const std::pair<const char*, uint16_t> Named[] = {{"Tab", KEY_TAB},
                                                             {"Enter", KEY_ENTER},
                                                             {"Escape", KEY_ESC},
                                                             {"Space", KEY_SPACE},
                                                             {"Backspace", KEY_BACKSPACE},
                                                             {"Delete", KEY_DELETE},
                                                             {"Home", KEY_HOME},
                                                             {"End", KEY_END},
                                                             {"Up", KEY_UP},
                                                             {"Down", KEY_DOWN},
                                                             {"Left", KEY_LEFT},
                                                             {"Right", KEY_RIGHT},
                                                             {"F11", KEY_F11},
                                                             {"F12", KEY_F12}};
    for (const auto& [name, value] : Named)
    {
        if (word == name)
        {
            *code = value;
            return true;
        }
    }
    if (word.size() == 1)
    {
        // Linux's codes run along the keyboard's rows.
        static const std::pair<const char*, uint16_t> Rows[] = {
            {"QWERTYUIOP", KEY_Q}, {"ASDFGHJKL", KEY_A}, {"ZXCVBNM", KEY_Z}, {"1234567890", KEY_1}};
        for (const auto& [row, first] : Rows)
        {
            const char* at = strchr(row, word[0]);
            if (at != nullptr && *at != 0)
            {
                *code = static_cast<uint16_t>(first + (at - row));
                return true;
            }
        }
    }
    // F1 to F10 are consecutive.
    if (word.size() >= 2 && word.size() <= 3 && word[0] == 'F' && word[1] != '0' &&
        word.find_first_not_of("0123456789", 1) == std::string::npos)
    {
        const long number = strtol(word.c_str() + 1, nullptr, 10);
        if (number <= 10)
        {
            *code = static_cast<uint16_t>(KEY_F1 + (number - 1));
            return true;
        }
    }
    return false;
}

W::InjectPointer Report(int32_t x, int32_t y, uint32_t buttons)
{
    return {0, x, y, buttons, 0, 0};
}

constexpr uint32_t LeftButton = 1U << 0;
constexpr uint32_t RightButton = 1U << (BTN_RIGHT - BTN_LEFT);

} // namespace

bool ParseChord(const std::string& chord, Chord* parsed)
{
    uint32_t modifiers = 0;
    uint16_t code = 0;
    size_t from = 0;
    for (size_t plus = 0; plus != std::string::npos; from = plus + 1)
    {
        plus = chord.find('+', from);
        const std::string word = chord.substr(from, plus == std::string::npos ? plus : plus - from);
        bool modifier = false;
        for (const Modifier& entry : Modifiers)
        {
            if (word == entry.name)
            {
                modifiers |= entry.bit;
                modifier = true;
            }
        }
        // The key is the last word.
        if (!modifier && (plus != std::string::npos || !CodeOfKey(word, &code)))
        {
            return false;
        }
    }
    if (code == 0)
    {
        return false;
    }
    parsed->code = code;
    parsed->modifiers = modifiers;
    return true;
}

std::vector<W::InjectKey> ChordEvents(const Chord& chord)
{
    std::vector<uint32_t> codes;
    for (const Modifier& entry : Modifiers)
    {
        if ((chord.modifiers & entry.bit) != 0)
        {
            codes.push_back(entry.code);
        }
    }
    codes.push_back(chord.code);
    std::vector<W::InjectKey> events;
    events.reserve(codes.size() * 2);
    for (const uint32_t code : codes)
    {
        events.push_back({0, code, 1});
    }
    for (size_t at = codes.size(); at > 0; --at)
    {
        events.push_back({0, codes[at - 1], 0});
    }
    return events;
}

std::vector<W::InjectPointer> ClickEvents(int32_t x, int32_t y, bool right, bool twice)
{
    std::vector<W::InjectPointer> events = {Report(x, y, 0)};
    for (int click = 0; click < (twice ? 2 : 1); ++click)
    {
        events.push_back(Report(x, y, right ? RightButton : LeftButton));
        events.push_back(Report(x, y, 0));
    }
    return events;
}

std::vector<W::InjectPointer> DragEvents(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y)
{
    std::vector<W::InjectPointer> events = {Report(from_x, from_y, 0),
                                            Report(from_x, from_y, LeftButton)};
    events.reserve(DragSteps + 3);
    for (int32_t step = 1; step <= DragSteps; ++step)
    {
        events.push_back(Report(from_x + (to_x - from_x) * step / DragSteps,
                                from_y + (to_y - from_y) * step / DragSteps, LeftButton));
    }
    events.push_back(Report(to_x, to_y, 0));
    return events;
}

} // namespace FeatherOS::UITestCore
