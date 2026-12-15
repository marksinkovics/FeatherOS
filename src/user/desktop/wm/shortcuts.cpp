#include "user/desktop/wm/shortcuts.h"

namespace FeatherOS::Desktop::Wm
{

namespace
{

constexpr uint16_t KeyEsc = 1;
constexpr uint16_t KeyQ = 16;
constexpr uint16_t KeyW = 17;
constexpr uint16_t Key1 = 2;
constexpr uint16_t Key9 = 10;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyL = 38;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyGrave = 41;
constexpr uint16_t KeyM = 50;
constexpr uint16_t KeySpace = 57;
constexpr uint16_t KeyF5 = 63;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;

} // namespace

uint32_t WorkspaceOfKey(uint16_t code)
{
    return code >= Key1 && code <= Key9 ? static_cast<uint32_t>(code - Key1 + 1) : 0;
}

bool ActsOnWindow(Shortcut shortcut)
{
    switch (shortcut)
    {
    case Shortcut::Minimize:
    case Shortcut::Close:
    case Shortcut::SnapLeft:
    case Shortcut::SnapRight:
    case Shortcut::SnapUp:
    case Shortcut::RestoreOrMinimize:
        return true;
    default:
        return false;
    }
}

uint32_t ModifiersBesideSuper(uint32_t modifiers)
{
    uint32_t rest = modifiers & ~KeyModCapsLock;
    if ((rest & KeyModSuper) != 0)
    {
        rest &= ~KeyModSuper;
    }
    else
    {
        rest &= ~(KeyModControl | KeyModAlt);
    }
    return rest;
}

bool IsTableKey(uint16_t code, uint32_t beside_super)
{
    const Shortcut found = LookupShortcut(code, beside_super | KeyModSuper, true);
    return found != Shortcut::None && found != Shortcut::Reserved;
}

Shortcut LookupShortcut(uint16_t code, uint32_t modifiers, bool super_held)
{
    if (WorkspaceOfKey(code) != 0 && (modifiers & ~KeyModCapsLock) == KeyModControl)
    {
        return Shortcut::SwitchWorkspace;
    }
    if (!super_held)
    {
        return Shortcut::None;
    }
    const uint32_t rest = ModifiersBesideSuper(modifiers);
    if (code == KeyEsc && rest == (KeyModShift | KeyModAlt))
    {
        return Shortcut::EndShell;
    }
    if (code == KeyQ && rest == KeyModControl)
    {
        return Shortcut::Lock;
    }
    if (rest == KeyModControl && (code == KeyLeft || code == KeyRight))
    {
        return code == KeyLeft ? Shortcut::WorkspaceBack : Shortcut::WorkspaceForward;
    }
    const bool plain = rest == 0;
    const bool shifted = rest == KeyModShift;
    if (!plain && !shifted)
    {
        return Shortcut::None;
    }
    switch (code)
    {
    case KeyM:
        return plain ? Shortcut::Minimize : Shortcut::None;
    case KeyW:
        return plain ? Shortcut::Close : Shortcut::None;
    case KeyF5:
        return plain ? Shortcut::WindowMenu : Shortcut::None;
    case KeyLeft:
        return plain ? Shortcut::SnapLeft : Shortcut::None;
    case KeyRight:
        return plain ? Shortcut::SnapRight : Shortcut::None;
    case KeyUp:
        return plain ? Shortcut::SnapUp : Shortcut::None;
    case KeyDown:
        return plain ? Shortcut::RestoreOrMinimize : Shortcut::None;
    case KeyTab:
    case KeyGrave:
        return Shortcut::Switcher;
    case KeyO:
        return plain ? Shortcut::Overview : Shortcut::None;
    case KeyL:
        return plain ? Shortcut::Lock : Shortcut::None;
    case KeySpace:
        return Shortcut::Reserved;
    default:
        return Shortcut::None;
    }
}

} // namespace FeatherOS::Desktop::Wm
