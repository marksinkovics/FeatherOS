#ifndef FEATHEROS_USER_UI_EVENT_H
#define FEATHEROS_USER_UI_EVENT_H

#include "geometry.h"
#include "tokens.h"

#include <stdint.h>

namespace FeatherOS::UI
{

class SurfaceHost;

// The bits of a modifier mask; they equal the kernel's FB_MOD_* (checked by the unit tests).
enum class Modifier : uint8_t
{
    Shift = 1,
    Control = 2,
    Alt = 4,
    CapsLock = 8,
    Super = 16,
};

constexpr uint8_t Mask(Modifier modifier)
{
    return static_cast<uint8_t>(modifier);
}

// Pointer buttons are bits, so a set of held buttons is a mask.
enum class Button : uint8_t
{
    Left = 1,
    Right = 2,
    Middle = 4,
};

enum class PointerKind : uint8_t
{
    Enter,
    Leave,
    Move,
    Press,
    Release,
    Scroll,
    // The widget held the pointer and lost it without a release (focus lost, popup done,
    // PointerLeave): it must drop any drag or pressed state.
    Cancel,
};

// A widget's handler sees `position` in its own coordinates. `button` is the button that changed
// (Press and Release), `buttons` the mask held after the event. `click_count` counts presses of the
// same button within 400 ms and 4 px of each other, 1 to 3 (a fourth starts again at 1); a
// Release carries its press's. Scrolls are in notches, positive down and to the right.
struct PointerEvent
{
    PointerKind kind = PointerKind::Move;
    Point position{0, 0};
    Button button = Button::Left;
    uint8_t buttons = 0;
    uint8_t modifiers = 0;
    uint8_t click_count = 0;
    int32_t scroll_x = 0;
    int32_t scroll_y = 0;
};

enum class KeyAction : uint8_t
{
    Press,
    Repeat,
    Release,
};

// Linux's key codes, as the kernel and M39 give them; the keymap of A2a names the rest.
constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeySpace = 57;

struct KeyEvent
{
    uint16_t code = 0;
    KeyAction action = KeyAction::Press;
    uint8_t modifiers = 0;
};

enum class HostEventKind : uint8_t
{
    PointerEnter,
    PointerLeave,
    PointerMove,
    PointerButton,
    PointerScroll,
    Key,
    KeyFocus,
    Resized,
    FrameReady,
    ThemeChanged,
    CloseRequested,
    PopupDone,
    Disconnected,
};

// What a host delivers. A pointer event names its surface: null is the window, anything else a
// popup's host (which no window knows before A5d, so it ignores those).
struct HostEvent
{
    HostEventKind kind = HostEventKind::Disconnected;
    const SurfaceHost* surface = nullptr;
    // Pointer events.
    Point position{0, 0};
    Button button = Button::Left;
    // PointerButton: a press. KeyFocus: the window has the keyboard.
    bool pressed = false;
    int32_t scroll_x = 0;
    int32_t scroll_y = 0;
    // Pointer events: what the host says is held, for the modifiers; Key: in `key`.
    uint8_t modifiers = 0;
    KeyEvent key;
    // ThemeChanged.
    ThemeId theme = ThemeId::Dusk;
    AccentId accent = AccentId::Default;
    bool reduce_motion = false;
};

// What a widget is, for tests and later for accessibility; a widget sets its own.
enum class Role : uint8_t
{
    Generic,
    Group,
    Label,
    Badge,
    Button,
    CheckBox,
    RadioButton,
    RadioGroup,
    Switch,
    SegmentedControl,
    Slider,
    ProgressBar,
    TextField,
    TextArea,
    ScrollView,
    TabList,
    Tab,
    TabPanel,
    List,
    ListItem,
    Table,
    IconGrid,
    Menu,
    MenuItem,
    Dialog,
    Alert,
    Toast,
    Tooltip,
};

} // namespace FeatherOS::UI

#endif
