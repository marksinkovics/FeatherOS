#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wm/shortcuts.h"

#include <cstdint>
#include <initializer_list>

namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Shortcut;

namespace
{

constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyGrave = 41;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyL = 38;
constexpr uint16_t KeyM = 50;
constexpr uint16_t KeySpace = 57;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyF5 = 63;
constexpr uint16_t KeyF4 = 62;
constexpr uint16_t KeyF6 = 64;
constexpr uint16_t KeyMeta = 125;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;

constexpr uint32_t Shift = Wm::KeyModShift;
constexpr uint32_t Control = Wm::KeyModControl;
constexpr uint32_t Alt = Wm::KeyModAlt;
constexpr uint32_t Caps = Wm::KeyModCapsLock;
constexpr uint32_t Super = Wm::KeyModSuper;

} // namespace

TEST_CASE("every row of the shortcut table, with Super held", "[wm][shortcuts]")
{
    CHECK(Wm::LookupShortcut(KeyW, Super, true) == Shortcut::Close);
    CHECK(Wm::LookupShortcut(KeyM, Super, true) == Shortcut::Minimize);
    CHECK(Wm::LookupShortcut(KeyL, Super, true) == Shortcut::Lock);
    CHECK(Wm::LookupShortcut(16, Super | Control, true) == Shortcut::Lock);
    CHECK(Wm::LookupShortcut(16, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(16, Super | Control | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeySpace, Super, true) == Shortcut::Reserved);
    // Shift: only Space has a shifted row (design 1.4); the others are the client's.
    CHECK(Wm::LookupShortcut(KeySpace, Super | Shift, true) == Shortcut::Reserved);
    CHECK(Wm::LookupShortcut(KeyW, Super | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyM, Super | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyL, Super | Shift, true) == Shortcut::None);
    // A key that is not in the table, the Super key itself included.
    CHECK(Wm::LookupShortcut(KeyA, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyMeta, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(0, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(0xFFFF, Super, true) == Shortcut::None);
}

TEST_CASE("without Super nothing is a shortcut, whatever else is held", "[wm][shortcuts]")
{
    for (const uint16_t key : {KeyW, KeyM, KeyL, KeySpace, KeyA})
    {
        for (const uint32_t modifiers : {uint32_t{0}, Shift, Control, Alt, Caps, Control | Alt,
                                         Super})
        {
            // The bit alone does not count: the seat says whether Super is held.
            CHECK(Wm::LookupShortcut(key, modifiers, false) == Shortcut::None);
        }
    }
}

TEST_CASE("Caps Lock is no modifier of the table", "[wm][shortcuts]")
{
    CHECK(Wm::LookupShortcut(KeyW, Super | Caps, true) == Shortcut::Close);
    CHECK(Wm::LookupShortcut(KeyM, Super | Caps, true) == Shortcut::Minimize);
    CHECK(Wm::LookupShortcut(KeySpace, Super | Caps | Shift, true) == Shortcut::Reserved);
    CHECK(Wm::LookupShortcut(KeyW, Super | Caps | Shift, true) == Shortcut::None);
}

TEST_CASE("any other modifier with Super keeps the key from the table", "[wm][shortcuts]")
{
    for (const uint16_t key : {KeyW, KeyM, KeyL, KeySpace})
    {
        for (const uint32_t extra : {Control, Alt, Control | Alt, Control | Shift, Alt | Shift})
        {
            CHECK(Wm::LookupShortcut(key, Super | extra, true) == Shortcut::None);
        }
    }
}

TEST_CASE("Control and Alt together stand for Super when the seat says so", "[wm][shortcuts]")
{
    // The seat's super_held is true with Control and Alt and no Super bit: they are the modifier
    // that formed it and are not counted again.
    CHECK(Wm::LookupShortcut(KeyW, Control | Alt, true) == Shortcut::Close);
    CHECK(Wm::LookupShortcut(KeyM, Control | Alt, true) == Shortcut::Minimize);
    CHECK(Wm::LookupShortcut(KeySpace, Control | Alt | Shift, true) == Shortcut::Reserved);
    CHECK(Wm::LookupShortcut(KeyW, Control | Alt | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyW, Control | Alt | Caps, true) == Shortcut::Close);
    // The same keys when the seat does not count them as Super.
    CHECK(Wm::LookupShortcut(KeyW, Control | Alt, false) == Shortcut::None);
    // With the Super bit set, it is the one that formed Super, and Control and Alt are extra.
    CHECK(Wm::LookupShortcut(KeyW, Control | Alt | Super, true) == Shortcut::None);
    // One of the two alone is not Super: the seat says false, and nothing is a shortcut.
    CHECK(Wm::LookupShortcut(KeyW, Control, false) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyW, Alt, false) == Shortcut::None);
}

TEST_CASE("F5 with Super is the window menu, plain or with Control and Alt as Super", "[wm][shortcuts]")
{
    CHECK(Wm::LookupShortcut(KeyF5, Super, true) == Shortcut::WindowMenu);
    CHECK(Wm::LookupShortcut(KeyF5, Super | Caps, true) == Shortcut::WindowMenu);
    CHECK(Wm::LookupShortcut(KeyF5, Control | Alt, true) == Shortcut::WindowMenu);
    // Shifted, or with another modifier, or without Super, it is the client's.
    CHECK(Wm::LookupShortcut(KeyF5, Super | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyF5, Super | Control, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyF5, Super | Alt, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyF5, 0, false) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyF5, Super, false) == Shortcut::None);
    // Its neighbours are not in the table.
    CHECK(Wm::LookupShortcut(KeyF4, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyF6, Super, true) == Shortcut::None);
}

TEST_CASE("the arrows with Super snap, maximize, restore or minimize, and only plain", "[wm][shortcuts]")
{
    CHECK(Wm::LookupShortcut(KeyLeft, Super, true) == Shortcut::SnapLeft);
    CHECK(Wm::LookupShortcut(KeyRight, Super, true) == Shortcut::SnapRight);
    CHECK(Wm::LookupShortcut(KeyUp, Super, true) == Shortcut::SnapUp);
    CHECK(Wm::LookupShortcut(KeyDown, Super, true) == Shortcut::RestoreOrMinimize);
    CHECK(Wm::LookupShortcut(KeyLeft, Super | Caps, true) == Shortcut::SnapLeft);
    CHECK(Wm::LookupShortcut(KeyDown, Control | Alt, true) == Shortcut::RestoreOrMinimize);
    for (const uint16_t key : {KeyLeft, KeyRight, KeyUp, KeyDown})
    {
        // The table has no shifted arrow; with another modifier, or without Super, it is the
        // client's.
        for (const uint32_t extra : {Shift, Control, Alt, Control | Shift})
        {
            // Control with Left or Right steps the desks.
            if (extra == Control && (key == KeyLeft || key == KeyRight))
            {
                continue;
            }
            CHECK(Wm::LookupShortcut(key, Super | extra, true) == Shortcut::None);
        }
        CHECK(Wm::LookupShortcut(key, 0, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, Super, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, Control | Alt, false) == Shortcut::None);
    }
    // The keys beside them are not in the table.
    for (const uint16_t key : {uint16_t{102}, uint16_t{104}, uint16_t{107}, uint16_t{109}})
    {
        CHECK(Wm::LookupShortcut(key, Super, true) == Shortcut::None);
    }
}

TEST_CASE("the digits 1 to 9 with Control alone switch, and only they (T23)", "[wm][shortcuts]")
{
    for (uint16_t code = 2; code <= 10; ++code)
    {
        CHECK(Wm::WorkspaceOfKey(code) == code - 1U);
        // Also with --ctrl-alt-super, where Super is not held without Alt.
        CHECK(Wm::LookupShortcut(code, Control, false) == Shortcut::SwitchWorkspace);
        CHECK(Wm::LookupShortcut(code, Control | Caps, false) == Shortcut::SwitchWorkspace);
        CHECK(Wm::LookupShortcut(code, Super, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Super | Shift, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Control | Alt, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Control | Alt | Shift, true) == Shortcut::None);
        // Another modifier, or none, is the client's.
        CHECK(Wm::LookupShortcut(code, Super | Control, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Super | Alt | Shift, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Control | Alt | Super, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Control | Alt, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Control | Shift, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, 0, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Shift, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Super, false) == Shortcut::None);
        CHECK_FALSE(Wm::IsTableKey(code, 0));
        CHECK_FALSE(Wm::IsTableKey(code, Shift));
        CHECK_FALSE(Wm::IsTableKey(code, Control));
    }
    // Escape, 0 and the keys after the row are not digits 1 to 9.
    for (const uint16_t code : {uint16_t{0}, uint16_t{1}, uint16_t{11}, uint16_t{12}, uint16_t{13}})
    {
        CHECK(Wm::WorkspaceOfKey(code) == 0);
        CHECK(Wm::LookupShortcut(code, Super, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(code, Super | Shift, true) == Shortcut::None);
    }
    CHECK(Wm::WorkspaceOfKey(0xFFFF) == 0);
}

TEST_CASE("Tab and Grave with Super are the switcher, Shift going back, also as Control and Alt",
          "[wm][shortcuts][switcher]")
{
    for (const uint16_t key : {KeyTab, KeyGrave})
    {
        CHECK(Wm::LookupShortcut(key, Super, true) == Shortcut::Switcher);
        CHECK(Wm::LookupShortcut(key, Super | Shift, true) == Shortcut::Switcher);
        CHECK(Wm::LookupShortcut(key, Super | Caps, true) == Shortcut::Switcher);
        CHECK(Wm::LookupShortcut(key, Control | Alt, true) == Shortcut::Switcher);
        CHECK(Wm::LookupShortcut(key, Control | Alt | Shift, true) == Shortcut::Switcher);
        // Another modifier, or no Super, leaves the key to the client.
        CHECK(Wm::LookupShortcut(key, Super | Control, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, Super | Alt | Shift, true) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, Alt, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, Shift, false) == Shortcut::None);
        CHECK(Wm::LookupShortcut(key, 0, false) == Shortcut::None);
    }
}

TEST_CASE("O with Super is the overview, also as Control and Alt, and nothing with Shift or another "
          "modifier",
          "[wm][shortcuts][overview]")
{
    CHECK(Wm::LookupShortcut(KeyO, Super, true) == Shortcut::Overview);
    CHECK(Wm::LookupShortcut(KeyO, Super | Caps, true) == Shortcut::Overview);
    CHECK(Wm::LookupShortcut(KeyO, Control | Alt, true) == Shortcut::Overview);
    CHECK(Wm::LookupShortcut(KeyO, Super | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyO, Super | Control, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyO, Super | Alt, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyO, Shift, false) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyO, 0, false) == Shortcut::None);
}

TEST_CASE("Super+Shift+Alt+Esc is the compositor's own key, and only that chord", "[wm][shortcuts]")
{
    constexpr uint16_t KeyEsc = 1;
    CHECK(Wm::LookupShortcut(KeyEsc, Super | Shift | Alt, true) == Shortcut::EndShell);
    CHECK(Wm::LookupShortcut(KeyEsc, Super | Shift | Alt | Caps, true) == Shortcut::EndShell);
    CHECK(Wm::LookupShortcut(KeyEsc, Super | Shift, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyEsc, Super | Alt, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyEsc, Super, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyEsc, Super | Shift | Alt | Control, true) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyEsc, Shift | Alt, false) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyA, Super | Shift | Alt, true) == Shortcut::None);
    // With Control and Alt standing for Super the chord needs the real Super: Alt is spent.
    CHECK(Wm::LookupShortcut(KeyEsc, Control | Alt | Shift, true) == Shortcut::None);
}

TEST_CASE("Control and Super with Left or Right step the desks", "[wm][shortcuts]")
{
    CHECK(Wm::LookupShortcut(KeyLeft, Super | Control, true) == Shortcut::WorkspaceBack);
    CHECK(Wm::LookupShortcut(KeyRight, Super | Control, true) == Shortcut::WorkspaceForward);
    CHECK(Wm::LookupShortcut(KeyLeft, Super, true) == Shortcut::SnapLeft);
    CHECK(Wm::LookupShortcut(KeyLeft, Control, false) == Shortcut::None);
    CHECK(Wm::LookupShortcut(KeyRight, Super | Control | Shift, true) == Shortcut::None);
    CHECK_FALSE(Wm::ActsOnWindow(Shortcut::WorkspaceBack));
    CHECK_FALSE(Wm::ActsOnWindow(Shortcut::WorkspaceForward));
}

TEST_CASE("the shortcuts that act on a window are the ones a layer's keyboard takes", "[wm][shortcuts]")
{
    for (const Shortcut shortcut : {Shortcut::Minimize, Shortcut::Close, Shortcut::SnapLeft,
                                    Shortcut::SnapRight, Shortcut::SnapUp,
                                    Shortcut::RestoreOrMinimize})
    {
        CHECK(Wm::ActsOnWindow(shortcut));
    }
    for (const Shortcut shortcut :
         {Shortcut::None, Shortcut::WindowMenu, Shortcut::SwitchWorkspace, Shortcut::Switcher,
          Shortcut::Overview, Shortcut::Lock, Shortcut::Reserved, Shortcut::EndShell})
    {
        CHECK_FALSE(Wm::ActsOnWindow(shortcut));
    }
}

TEST_CASE("the modifiers a registered shortcut is compared by", "[wm][shortcuts]")
{
    CHECK(Wm::ModifiersBesideSuper(Super) == 0);
    CHECK(Wm::ModifiersBesideSuper(Super | Shift) == Shift);
    CHECK(Wm::ModifiersBesideSuper(Super | Caps) == 0);
    CHECK(Wm::ModifiersBesideSuper(Super | Control | Alt) == (Control | Alt));
    // With no Super bit Control and Alt are what formed it.
    CHECK(Wm::ModifiersBesideSuper(Control | Alt) == 0);
    CHECK(Wm::ModifiersBesideSuper(Control | Alt | Shift) == Shift);
    CHECK(Wm::ModifiersBesideSuper(Control | Alt | Shift | Caps) == Shift);
    // What LookupShortcut compares is the same number.
    for (uint32_t modifiers = 0; modifiers < 32; ++modifiers)
    {
        CHECK(Wm::LookupShortcut(KeyW, modifiers, true) ==
              (Wm::ModifiersBesideSuper(modifiers) == 0 ? Shortcut::Close : Shortcut::None));
    }
}

TEST_CASE("a key of the table may not be registered, one it only reserves may", "[wm][shortcuts]")
{
    constexpr uint16_t KeyQ = 16;
    constexpr uint16_t KeyH = 35;
    constexpr uint16_t KeyEsc = 1;
    // Table.
    CHECK(Wm::IsTableKey(KeyW, 0));
    CHECK(Wm::IsTableKey(KeyM, 0));
    CHECK(Wm::IsTableKey(KeyTab, 0));
    CHECK(Wm::IsTableKey(KeyTab, Shift));
    CHECK(Wm::IsTableKey(KeyO, 0));
    CHECK(Wm::IsTableKey(KeyF5, 0));
    CHECK(Wm::IsTableKey(KeyUp, 0));
    CHECK(Wm::IsTableKey(KeyEsc, Shift | Alt));
    // The two that are reserved, Lock (the compositor's own key), and what the shell names beside them.
    CHECK_FALSE(Wm::IsTableKey(KeySpace, 0));
    CHECK_FALSE(Wm::IsTableKey(KeySpace, Shift));
    CHECK(Wm::IsTableKey(KeyL, 0));
    CHECK(Wm::IsTableKey(KeyQ, Control));
    CHECK_FALSE(Wm::IsTableKey(KeyQ, 0));
    CHECK_FALSE(Wm::IsTableKey(KeyH, 0));
    CHECK_FALSE(Wm::IsTableKey(KeyEsc, Alt));
    // Another modifier makes it another key.
    CHECK_FALSE(Wm::IsTableKey(KeyW, Control));
    CHECK_FALSE(Wm::IsTableKey(KeyW, Alt));
    CHECK_FALSE(Wm::IsTableKey(KeyW, Shift));
    CHECK_FALSE(Wm::IsTableKey(KeyM, Shift | Control));
    // It is the table's own answer: no key the table names is allowed, none that it does not is not.
    for (uint32_t code = 1; code <= 0x2FF; ++code)
    {
        for (uint32_t modifiers = 0; modifiers < 8; ++modifiers)
        {
            const Shortcut found =
                Wm::LookupShortcut(static_cast<uint16_t>(code), Super | modifiers, true);
            CHECK(Wm::IsTableKey(static_cast<uint16_t>(code), modifiers) ==
                  (found != Shortcut::None && found != Shortcut::Reserved));
        }
    }
}
