#ifndef FEATHEROS_USER_UI_EVENT_H
#define FEATHEROS_USER_UI_EVENT_H

#include "user/ui/drag.h"
#include "geometry.h"
#include "tokens.h"

#include <memory>
#include <stddef.h>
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
    // Right Alt in a layout with a third level (then Alt is not set); the kernel's bit 32.
    AltGr = 32,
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
    // The mouse's side button: BTN_SIDE or BTN_BACK on the wire.
    Back = 8,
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
    LayerDone,
    Disconnected,
    // An input method's uncommitted text (`text`, the offsets, `preedit_end`) and its final text.
    Preedit,
    Commit,
    // A drag over the window (`position`, `drag`), gone from it, dropped on it (`drop`,
    // `drag_action`), and the end of one that started here (`drag_action`, 0 for nothing done).
    DragOver,
    DragLeave,
    Drop,
    DragEnd,
};

// The longest text a Preedit or Commit event carries, a terminating NUL included.
constexpr size_t HostTextCapacity = 256;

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
    // Preedit and Commit: `text_size` bytes of `text`. A Preedit with `preedit_end` says the
    // composition ended without a commit; its text is empty.
    uint16_t text_size = 0;
    bool preedit_end = false;
    uint32_t cursor_begin = 0;
    uint32_t cursor_end = 0;
    uint32_t segment_begin = 0;
    uint32_t segment_end = 0;
    char text[HostTextCapacity] = {};
    DragInfo drag;
    uint32_t drag_action = 0;
    std::shared_ptr<const DropData> drop;
};

// What a widget is, for tests and for accessibility; a widget sets its own.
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
    // The numbers after Tooltip are the wire's (design 2.1); a reader treats an unknown one as
    // Generic.
    Window,
    Pane,
    Heading,
    Image,
    Separator,
    MenuBar,
    ColumnHeader,
    Row,
    Cell,
    Terminal,
    Canvas,
};

} // namespace FeatherOS::UI

#endif
