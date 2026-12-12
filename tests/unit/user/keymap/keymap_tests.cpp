#include <catch2/catch_test_macros.hpp>

#include "user/keymap/keymap.h"

#include <string>

namespace
{

namespace K = FeatherOS::Keymap;

uint32_t At(uint8_t layout, uint16_t code, bool shift = false, bool third = false,
            bool caps = false)
{
    return K::Lookup(layout, code, shift, third, caps);
}

// Key codes of the keys the tests name.
constexpr uint16_t Key2 = 3;
constexpr uint16_t Key3 = 4;
constexpr uint16_t Key4 = 5;
constexpr uint16_t Key0 = 11;
constexpr uint16_t KeyQ = 16;
constexpr uint16_t KeyE = 18;
constexpr uint16_t KeyZ = 21;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyApostrophe = 40;
constexpr uint16_t KeyGrave = 41;
constexpr uint16_t KeyBackslash = 43;
constexpr uint16_t KeyYUs = 44;
constexpr uint16_t Key102 = 86;
constexpr uint16_t KeySpace = 57;

} // namespace

TEST_CASE("keymap: the US layout is the old table", "[keymap]")
{
    CHECK(At(K::LayoutUs, KeyA) == 'a');
    CHECK(At(K::LayoutUs, KeyA, true) == 'A');
    CHECK(At(K::LayoutUs, KeyA, false, false, true) == 'A');
    CHECK(At(K::LayoutUs, KeyA, true, false, true) == 'a');
    CHECK(At(K::LayoutUs, Key2, true) == '@');
    CHECK(At(K::LayoutUs, KeyBackslash) == '\\');
    CHECK(At(K::LayoutUs, KeyGrave, true) == '~');
    CHECK(At(K::LayoutUs, Key102) == 0);
    CHECK(At(K::LayoutUs, KeyA, false, true) == 0);
    CHECK(At(K::LayoutUs, KeySpace) == ' ');
}

TEST_CASE("keymap: UK moves the quote, hash and pound keys", "[keymap]")
{
    CHECK(At(K::LayoutGb, Key2, true) == '"');
    CHECK(At(K::LayoutGb, Key3, true) == 0xA3);
    CHECK(At(K::LayoutGb, Key4, false, true) == 0x20AC);
    CHECK(At(K::LayoutGb, KeyApostrophe, true) == '@');
    CHECK(At(K::LayoutGb, KeyBackslash) == '#');
    CHECK(At(K::LayoutGb, KeyBackslash, true) == '~');
    CHECK(At(K::LayoutGb, Key102) == '\\');
    CHECK(At(K::LayoutGb, Key102, true) == '|');
    CHECK(At(K::LayoutGb, KeyGrave, true) == 0xAC);
    CHECK(At(K::LayoutGb, KeyE, false, true) == 'e');
    CHECK(At(K::LayoutGb, KeyGrave, false, true) == '|');
    CHECK(At(K::LayoutGb, Key102, true, true) == 0xA6);
    CHECK(At(K::LayoutGb, KeyQ) == 'q');
}

TEST_CASE("keymap: Hungarian swaps Y and Z, adds accented letters and a third level", "[keymap]")
{
    CHECK(At(K::LayoutHu, KeyZ) == 'z');
    CHECK(At(K::LayoutHu, KeyYUs) == 'y');
    CHECK(At(K::LayoutHu, Key0) == 0xF6);
    CHECK(At(K::LayoutHu, Key0, true) == 0xD6);
    CHECK(At(K::LayoutHu, Key0, false, false, true) == 0xD6);
    CHECK(At(K::LayoutHu, Key102) == 0xED);
    CHECK(At(K::LayoutHu, Key102, false, true) == '<');
    CHECK(At(K::LayoutHu, Key102, true, true) == '>');
    CHECK(At(K::LayoutHu, KeyQ, false, true) == '\\');
    CHECK(At(K::LayoutHu, KeyGrave) == '0');
    CHECK(At(K::LayoutHu, KeyGrave, true) == 0xA7);
    CHECK(At(K::LayoutHu, Key2, true) == '"');
    CHECK(At(K::LayoutHu, KeyBackslash) == 0x171);
    // Caps Lock leaves a digit's symbol alone.
    CHECK(At(K::LayoutHu, Key2, false, false, true) == '2');
    CHECK(At(K::LayoutHu, Key2, false, true) == (K::DeadFlag | 6));
}

namespace
{

struct Reference
{
    uint8_t layout;
    uint16_t code;
    uint32_t levels[4];
};

constexpr uint32_t D(uint32_t number)
{
    return K::DeadFlag | number;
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
constexpr uint8_t LayoutGb = K::LayoutGb;
constexpr uint8_t LayoutHu = K::LayoutHu;

constexpr Reference References[] = {
#include "keymap_reference.inc"
};

} // namespace

TEST_CASE("keymap: every layer of every UK and Hungarian key matches xkeyboard-config", "[keymap]")
{
    for (const Reference& ref : References)
    {
        for (unsigned level = 0; level < 4; ++level)
        {
            INFO("layout " << int(ref.layout) << " code " << ref.code << " level " << level);
            CHECK(At(ref.layout, ref.code, (level & 1) != 0, level >= 2) == ref.levels[level]);
        }
    }
}

TEST_CASE("keymap: dead keys join the letters Unicode composes", "[keymap]")
{
    // Hungarian's own letters, composed from the accent and the base letter.
    CHECK(K::Compose(Acute, 'a') == 0xE1);
    CHECK(K::Compose(Acute, 'E') == 0xC9);
    CHECK(K::Compose(Diaeresis, 'o') == 0xF6);
    CHECK(K::Compose(Diaeresis, 'U') == 0xDC);
    CHECK(K::Compose(DoubleAcute, 'o') == 0x151);
    CHECK(K::Compose(DoubleAcute, 'U') == 0x170);
    CHECK(K::Compose(Caron, 'c') == 0x10D);
    CHECK(K::Compose(Cedilla, 's') == 0x15F);
    CHECK(K::Compose(Ring, 'u') == 0x16F);
    // The spacing forms are what the accents' own keys type on the Hungarian AltGr+Shift level.
    CHECK(K::DeadSpacing(Caron) == At(K::LayoutHu, 3, true, true));
    CHECK(K::DeadSpacing(Breve) == At(K::LayoutHu, 5, true, true));
    CHECK(K::DeadSpacing(Ring) == At(K::LayoutHu, 6, true, true));
    CHECK(K::DeadSpacing(Ogonek) == At(K::LayoutHu, 7, true, true));
    CHECK(K::DeadSpacing(Dot) == At(K::LayoutHu, 9, true, true));
    CHECK(K::DeadSpacing(Acute) == At(K::LayoutHu, 10, true, true));
    CHECK(K::DeadSpacing(DoubleAcute) == At(K::LayoutHu, 11, true, true));
    CHECK(K::DeadSpacing(Diaeresis) == At(K::LayoutHu, 12, true, true));
    CHECK(K::DeadSpacing(Cedilla) == At(K::LayoutHu, 13, true, true));
}

TEST_CASE("keymap: names and third levels", "[keymap]")
{
    uint8_t layout = 9;
    CHECK(K::FindLayout("hu", 2, &layout));
    CHECK(layout == K::LayoutHu);
    CHECK(K::FindLayout("gb", 2, &layout));
    CHECK(K::FindLayout("us", 2, &layout));
    CHECK(layout == K::LayoutUs);
    CHECK_FALSE(K::FindLayout("de", 2, &layout));
    CHECK_FALSE(K::FindLayout("hux", 3, &layout));
    CHECK_FALSE(K::FindLayout(nullptr, 0, &layout));
    CHECK(K::HasThirdLevel(K::LayoutHu));
    CHECK_FALSE(K::HasThirdLevel(K::LayoutUs));
    CHECK(std::string(K::LayoutName(200)) == "us");
}

TEST_CASE("keymap: dead keys compose, or give both", "[keymap]")
{
    char32_t out[2] = {};
    uint32_t dead = 0;
    // Hungarian dead acute (AltGr+9), then a: á.
    CHECK(K::Type(K::LayoutHu, &dead, 10, false, true, false, out) == 0);
    CHECK(dead == 1);
    REQUIRE(K::Type(K::LayoutHu, &dead, KeyA, false, false, false, out) == 1);
    CHECK(out[0] == 0xE1);
    CHECK(dead == 0);
    // A letter the accent cannot join: the accent, then the letter.
    K::Type(K::LayoutHu, &dead, 10, false, true, false, out);
    REQUIRE(K::Type(K::LayoutHu, &dead, 45, false, false, false, out) == 2);
    CHECK(out[0] == 0xB4);
    CHECK(out[1] == 'x');
    // Space gives the accent alone; the same dead key twice gives it once.
    K::Type(K::LayoutHu, &dead, 10, false, true, false, out);
    REQUIRE(K::Type(K::LayoutHu, &dead, KeySpace, false, false, false, out) == 1);
    CHECK(out[0] == 0xB4);
    K::Type(K::LayoutHu, &dead, 10, false, true, false, out);
    REQUIRE(K::Type(K::LayoutHu, &dead, 10, false, true, false, out) == 1);
    CHECK(out[0] == 0xB4);
    CHECK(dead == 0);
    // Shift joins a capital; a key that types nothing keeps the pending accent.
    K::Type(K::LayoutHu, &dead, 12, false, true, false, out);
    CHECK(K::Type(K::LayoutHu, &dead, 1, false, false, false, out) == 0);
    CHECK(dead == 3);
    REQUIRE(K::Type(K::LayoutHu, &dead, 24, true, false, false, out) == 1);
    CHECK(out[0] == 0xD6);
}

TEST_CASE("keymap: lookups stay inside the tables for every input", "[keymap]")
{
    for (unsigned layout = 0; layout < 300; layout += 7)
    {
        for (unsigned code = 0; code < 300; ++code)
        {
            for (unsigned mask = 0; mask < 8; ++mask)
            {
                const uint32_t entry = K::Lookup(static_cast<uint8_t>(layout),
                                                 static_cast<uint16_t>(code), (mask & 1) != 0,
                                                 (mask & 2) != 0, (mask & 4) != 0);
                if ((entry & K::DeadFlag) != 0)
                {
                    const uint32_t number = entry & ~K::DeadFlag;
                    REQUIRE(number >= 1);
                    REQUIRE(number <= K::MaxDead);
                    REQUIRE(K::DeadSpacing(number) != 0);
                }
            }
        }
    }
    CHECK(K::Compose(0, 'a') == 0);
    CHECK(K::Compose(99, 'a') == 0);
    CHECK(K::DeadSpacing(0) == 0);
    CHECK(K::DeadSpacing(13) == 0);
}
