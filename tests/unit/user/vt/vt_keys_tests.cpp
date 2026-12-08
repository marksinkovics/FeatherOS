#include <catch2/catch_test_macros.hpp>

#include "user/key_decoder.h"
#include "user/ui/event.h"
#include "user/ui/keymap.h"
#include "user/vt/keys.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;
namespace UI = FeatherOS::UI;
using FeatherOS::User::Key;
using FeatherOS::User::KeyDecoder;
using FeatherOS::User::KeyPress;

namespace
{

constexpr uint8_t Shift = static_cast<uint8_t>(UI::Modifier::Shift);
constexpr uint8_t Control = static_cast<uint8_t>(UI::Modifier::Control);
constexpr uint8_t Alt = static_cast<uint8_t>(UI::Modifier::Alt);
constexpr uint8_t Super = static_cast<uint8_t>(UI::Modifier::Super);

std::string Encode(uint16_t code, uint8_t modifiers = 0)
{
    char out[Vt::MaximumKeyBytes];
    const size_t length = Vt::EncodeKey(code, modifiers, out);
    REQUIRE(length <= Vt::MaximumKeyBytes);
    return {out, length};
}

// What the program's own decoder reads back from the bytes.
std::vector<KeyPress> Decode(const std::string& bytes)
{
    KeyDecoder decoder;
    std::vector<KeyPress> presses;
    KeyPress found[KeyDecoder::MaximumPresses];
    for (const char byte : bytes)
    {
        const size_t count = decoder.Feed(byte, found);
        presses.insert(presses.end(), found, found + count);
    }
    const size_t count = decoder.Flush(found);
    presses.insert(presses.end(), found, found + count);
    return presses;
}

struct Named
{
    uint16_t code;
    Key key;
};

constexpr Named Keys[] = {
    {UI::KeyEnter, Key::Enter}, {96, Key::Enter},       {UI::KeyTab, Key::Tab},
    {UI::KeyEscape, Key::Escape}, {14, Key::Backspace}, {103, Key::Up},
    {108, Key::Down},           {105, Key::Left},       {106, Key::Right},
    {102, Key::Home},           {107, Key::End},        {110, Key::Insert},
    {111, Key::Delete},         {104, Key::PageUp},     {109, Key::PageDown},
};

} // namespace

TEST_CASE("every key the decoder knows is encoded to bytes it reads back as that key", "[vt]")
{
    for (const Named& named : Keys)
    {
        const std::vector<KeyPress> presses = Decode(Encode(named.code));
        INFO("code " << named.code);
        REQUIRE(presses.size() == 1);
        CHECK(presses[0].key == named.key);
    }
    const std::vector<KeyPress> back = Decode(Encode(UI::KeyTab, Shift));
    REQUIRE(back.size() == 1);
    CHECK(back[0].key == Key::BackTab);
}

TEST_CASE("the function keys are one sequence the decoder takes whole", "[vt]")
{
    CHECK(Encode(59) == "\x1bOP");
    CHECK(Encode(62) == "\x1bOS");
    CHECK(Encode(63) == "\x1b[15~");
    CHECK(Encode(68) == "\x1b[21~");
    CHECK(Encode(87) == "\x1b[23~");
    CHECK(Encode(88) == "\x1b[24~");
    for (uint16_t code : {59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88})
    {
        const std::vector<KeyPress> presses = Decode(Encode(code));
        REQUIRE(presses.size() == 1);
        CHECK(presses[0].key == Key::Unknown);
    }
}

TEST_CASE("Control with a letter is its control byte and Alt puts an escape before", "[vt]")
{
    for (uint16_t code = 0; code < 256; ++code)
    {
        const char32_t letter = UI::KeyToCodePoint(code, 0);
        if (letter < 'a' || letter > 'z')
        {
            continue;
        }
        const std::string bytes = Encode(code, Control);
        INFO("letter " << static_cast<char>(letter));
        REQUIRE(bytes.size() == 1);
        CHECK(bytes[0] == static_cast<char>(letter - 'a' + 1));
        CHECK(Encode(code, Control | Shift) == bytes);
        const std::vector<KeyPress> presses = Decode(bytes);
        REQUIRE(presses.size() == 1);
        const bool plain = letter == 'i' || letter == 'j' || letter == 'm' || letter == 'h';
        if (!plain)
        {
            CHECK(presses[0].key == Key::Control);
            CHECK(presses[0].character == static_cast<char>(letter));
        }
        const std::vector<KeyPress> meta = Decode(Encode(code, Control | Alt));
        REQUIRE(meta.size() == 2);
        CHECK(meta[0].key == Key::Escape);
        CHECK(Encode(code, Control | Alt) == std::string("\x1b") + bytes);
    }
    CHECK(Encode(57, Control) == std::string(1, '\0'));
    CHECK(Encode(26, Control) == "\x1b");
    CHECK(Encode(43, Control) == "\x1c");
    CHECK(Encode(27, Control) == "\x1d");
    CHECK(Encode(7, Control | Shift) == "\x1e");
    CHECK(Encode(12, Control | Shift) == "\x1f");
    CHECK(Encode(2, Control).empty());
    CHECK(Encode(41, Control).empty());

    const std::vector<KeyPress> up = Decode(Encode(103, Alt));
    REQUIRE(up.size() == 2);
    CHECK(up[0].key == Key::Escape);
    CHECK(up[1].key == Key::Up);
}

TEST_CASE("keys that type text and Super combinations encode to nothing", "[vt]")
{
    for (uint16_t code : {2, 16, 30, 44, 57, 13})
    {
        CHECK(Encode(code).empty());
        CHECK(Encode(code, Shift).empty());
        CHECK(Encode(code, Alt).empty());
    }
    for (const Named& named : Keys)
    {
        CHECK(Encode(named.code, Super).empty());
        CHECK(Encode(named.code, Super | Control).empty());
    }
    CHECK(Encode(46, Super).empty());
}

TEST_CASE("no key and modifier makes more than the room given, or a sequence the decoder drops",
          "[vt]")
{
    for (uint32_t code = 0; code < 1024; ++code)
    {
        for (uint32_t modifiers = 0; modifiers < 32; ++modifiers)
        {
            const std::string bytes = Encode(static_cast<uint16_t>(code), static_cast<uint8_t>(modifiers));
            if (bytes.empty())
            {
                continue;
            }
            KeyDecoder decoder;
            KeyPress found[KeyDecoder::MaximumPresses];
            size_t keys = 0;
            for (const char byte : bytes)
            {
                keys += decoder.Feed(byte, found);
            }
            keys += decoder.Flush(found);
            INFO("code " << code << " modifiers " << modifiers);
            CHECK(keys >= 1);
            CHECK(keys <= 2);
            CHECK_FALSE(decoder.Pending());
        }
    }
}
