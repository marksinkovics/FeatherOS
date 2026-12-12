#include <catch2/catch_test_macros.hpp>

#include "kernel/input/input.h"
#include "kernel/input/keyboard.h"
#include "user/ui/event.h"
#include "user/ui/keymap.h"

#include <cstdint>
#include <string>

namespace Input = FeatherOS::Input;
namespace UI = FeatherOS::UI;

namespace
{

// What the kernel's keyboard types for `code`, with Num Lock on: 0 for a key that gives no
// printable character (control bytes and escape sequences included).
char32_t KernelCharacter(uint16_t code, bool shift, bool caps_lock)
{
    Input::SetLockState(caps_lock, true);
    Input::Keyboard keyboard;
    char bytes[Input::Keyboard::MaximumKeyBytes];
    if (shift)
    {
        keyboard.Press(Input::KeyCode::LeftShift, true, bytes);
    }
    char32_t result = 0;
    const size_t count = keyboard.Press(code, true, bytes);
    if (count == 1 && static_cast<uint8_t>(bytes[0]) >= 0x20 && static_cast<uint8_t>(bytes[0]) < 0x7F)
    {
        result = static_cast<uint8_t>(bytes[0]);
    }
    keyboard.Press(code, false, bytes);
    Input::SetLockState(false, false);
    return result;
}

uint8_t Modifiers(bool shift, bool caps_lock)
{
    return static_cast<uint8_t>((shift ? UI::Mask(UI::Modifier::Shift) : 0) |
                                (caps_lock ? UI::Mask(UI::Modifier::CapsLock) : 0));
}

} // namespace

TEST_CASE("ui keymap equals the kernel keyboard for every key, Shift and Caps Lock", "[ui]")
{
    for (const bool shift : {false, true})
    {
        for (const bool caps_lock : {false, true})
        {
            for (uint16_t code = 0; code < 256; ++code)
            {
                INFO("code " << code << " shift " << shift << " caps " << caps_lock);
                REQUIRE(UI::KeyToCodePoint(code, Modifiers(shift, caps_lock)) ==
                        KernelCharacter(code, shift, caps_lock));
            }
        }
    }
}

TEST_CASE("ui keymap types the US layout", "[ui]")
{
    const uint8_t shift = UI::Mask(UI::Modifier::Shift);
    const uint8_t caps = UI::Mask(UI::Modifier::CapsLock);
    CHECK(UI::KeyToCodePoint(30, 0) == U'a');
    CHECK(UI::KeyToCodePoint(30, shift) == U'A');
    CHECK(UI::KeyToCodePoint(30, caps) == U'A');
    CHECK(UI::KeyToCodePoint(30, shift | caps) == U'a');
    CHECK(UI::KeyToCodePoint(2, 0) == U'1');
    CHECK(UI::KeyToCodePoint(2, shift) == U'!');
    CHECK(UI::KeyToCodePoint(11, shift) == U')');
    CHECK(UI::KeyToCodePoint(43, shift) == U'|');
    CHECK(UI::KeyToCodePoint(41, shift) == U'~');
    CHECK(UI::KeyToCodePoint(UI::KeySpace, 0) == U' ');
}

TEST_CASE("ui keymap: Caps Lock changes letters only", "[ui]")
{
    const uint8_t caps = UI::Mask(UI::Modifier::CapsLock);
    for (uint16_t code = 0; code < 256; ++code)
    {
        const char32_t plain = UI::KeyToCodePoint(code, 0);
        const char32_t locked = UI::KeyToCodePoint(code, caps);
        const bool letter = (plain >= U'a' && plain <= U'z');
        INFO("code " << code);
        CHECK(locked == (letter ? plain - U'a' + U'A' : plain));
    }
}

TEST_CASE("ui keymap: the keypad always types its digits, operators and point", "[ui]")
{
    const std::string expected = "789-456+1230.";
    for (uint16_t index = 0; index < expected.size(); ++index)
    {
        CHECK(UI::KeyToCodePoint(71 + index, 0) == static_cast<char32_t>(expected[index]));
        CHECK(UI::KeyToCodePoint(71 + index, UI::Mask(UI::Modifier::Shift)) ==
              static_cast<char32_t>(expected[index]));
    }
    CHECK(UI::KeyToCodePoint(55, 0) == U'*');
    CHECK(UI::KeyToCodePoint(98, 0) == U'/');
    CHECK(UI::KeyToCodePoint(96, 0) == 0);
}

TEST_CASE("ui keymap: keys that type nothing give 0", "[ui]")
{
    for (const uint16_t code : {uint16_t{0}, uint16_t{1}, uint16_t{14}, uint16_t{15}, uint16_t{28},
                                uint16_t{29}, uint16_t{42}, uint16_t{54}, uint16_t{56}, uint16_t{58},
                                uint16_t{59}, uint16_t{68}, uint16_t{69}, uint16_t{87}, uint16_t{96},
                                uint16_t{102}, uint16_t{103}, uint16_t{105}, uint16_t{106},
                                uint16_t{108}, uint16_t{111}, uint16_t{125}, uint16_t{0xFFFF}})
    {
        INFO("code " << code);
        CHECK(UI::KeyToCodePoint(code, 0) == 0);
        CHECK(UI::KeyToCodePoint(code, 0xFF) == 0);
    }
}

TEST_CASE("ui keymap ignores Control, Alt and Super", "[ui]")
{
    const uint8_t others = UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Alt) |
                           UI::Mask(UI::Modifier::Super);
    for (uint16_t code = 0; code < 256; ++code)
    {
        CHECK(UI::KeyToCodePoint(code, others) == UI::KeyToCodePoint(code, 0));
    }
}

TEST_CASE("ui keymap follows the layout, the third level and the dead keys", "[ui]")
{
    const uint8_t shift = UI::Mask(UI::Modifier::Shift);
    const uint8_t altgr = UI::Mask(UI::Modifier::AltGr);
    UI::SetKeyboardLayout(1);
    CHECK(UI::KeyToCodePoint(3, shift) == U'"');
    CHECK(UI::KeyToCodePoint(4, shift) == char32_t{0xA3});
    // AltGr counts only in a layout that has a third level.
    CHECK(UI::KeyToCodePoint(5, altgr) == char32_t{0x20AC});
    UI::SetKeyboardLayout(0);
    CHECK(UI::KeyToCodePoint(5, altgr) == U'4');
    UI::SetKeyboardLayout(2);
    CHECK(UI::KeyToCodePoint(21, 0) == U'z');
    CHECK(UI::KeyToCodePoint(11, 0) == char32_t{0xF6});
    CHECK(UI::KeyToCodePoint(10, altgr) == 0);
    char32_t out[2] = {};
    CHECK(UI::KeyToText(10, altgr, out) == 0);
    REQUIRE(UI::KeyToText(30, 0, out) == 1);
    CHECK(out[0] == char32_t{0xE1});
    // The keypad types as it does on US.
    CHECK(UI::KeyToCodePoint(71, 0) == U'7');
    // A layout change drops a waiting dead key; the same layout again does not.
    UI::KeyToText(10, altgr, out);
    UI::SetKeyboardLayout(2);
    REQUIRE(UI::KeyToText(30, 0, out) == 1);
    CHECK(out[0] == char32_t{0xE1});
    UI::KeyToText(10, altgr, out);
    UI::SetKeyboardLayout(1);
    REQUIRE(UI::KeyToText(30, 0, out) == 1);
    CHECK(out[0] == U'a');
    UI::SetKeyboardLayout(77);
    CHECK(UI::KeyboardLayout() == 0);
}
