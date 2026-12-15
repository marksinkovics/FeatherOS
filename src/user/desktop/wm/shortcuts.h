#ifndef FEATHEROS_USER_DESKTOP_WM_SHORTCUTS_H
#define FEATHEROS_USER_DESKTOP_WM_SHORTCUTS_H

#include <stdint.h>

// The desktop's keyboard shortcuts in one table (design M40 1.4). Pure: a key and the modifiers in,
// a name out. What a shortcut does is the compositor's.
namespace FeatherOS::Desktop::Wm
{

// The modifier bits of /dev/fb0's key events (FB_MOD_*), restated so that the policy includes no
// system header; the compositor's seat has a test that pins them against the originals.
constexpr uint32_t KeyModShift = 1;
constexpr uint32_t KeyModControl = 2;
constexpr uint32_t KeyModAlt = 4;
constexpr uint32_t KeyModCapsLock = 8;
constexpr uint32_t KeyModSuper = 16;

enum class Shortcut : uint8_t
{
    // Not in the table: the key goes to the client.
    None,
    Minimize,
    Close,
    // Left, Right and Up: the focused window to a half or the work area, the same again restoring.
    SnapLeft,
    SnapRight,
    SnapUp,
    // Down: a window in a zone is restored, any other minimized.
    RestoreOrMinimize,
    // F5: the focused window's menu, with the keyboard in it.
    WindowMenu,
    // Control with 1 to 9, without Super: the workspace of WorkspaceOfKey. A title drag takes its
    // window along.
    SwitchWorkspace,
    // Control+Super with Left or Right: the previous or next desk; past either end it stops, or
    // goes round when the look says wrap.
    WorkspaceBack,
    WorkspaceForward,
    // Tab and Grave, with Shift going back: the switcher opens, or steps.
    Switcher,
    // O: the overview opens, or closes.
    Overview,
    // L, and Control with Q: the compositor closes the desk and asks `desktop` to lock (M43 D5).
    Lock,
    // Taken, and nothing yet (design 1.4: Space, Shift+Space).
    Reserved,
    // Super+Shift+Alt+Esc: the compositor's own key, which ends a shell that covers the screen
    // (design 1.3). Taken whatever is open.
    EndShell,
};

// `super_held` is the seat's: the Super bit, or Control and Alt together when it counts them. The
// modifiers that formed it and Caps Lock are removed; the rest must be exactly none or Shift, or a
// chord the table names. SwitchWorkspace alone needs no Super: the modifiers less Caps Lock are
// exactly Control. A key is a Linux key code.
Shortcut LookupShortcut(uint16_t code, uint32_t modifiers, bool super_held);

// What LookupShortcut compares: the modifiers less Caps Lock and the ones that formed Super (Super
// itself, or Control and Alt when they count as Super).
uint32_t ModifiersBesideSuper(uint32_t modifiers);

// A key the table takes for itself, which a shell may not register (design M42 1.4): any but the
// ones it only reserves (Space, Shift+Space). `beside_super` is as ModifiersBesideSuper gives.
bool IsTableKey(uint16_t code, uint32_t beside_super);

// The shortcuts that act on the focused window (W, M, the arrows): taken and ignored
// while a layer of the shell has the keyboard (design 1.4).
bool ActsOnWindow(Shortcut shortcut);

// The workspace a digit key names, 1 to 9; 0 for any other key.
uint32_t WorkspaceOfKey(uint16_t code);

} // namespace FeatherOS::Desktop::Wm

#endif
