#ifndef FEATHEROS_USER_DESKTOP_WIRE_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Wire
{

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the wire is little-endian, copied as is");

constexpr uint32_t Magic = 0x4B534446; // "FDSK"
// M43 and M44 each raised it from 3, so the two together are 5. M44 raised it once for all its
// additions (design 1.11); the numbers it takes, which later parts add with their bodies:
// requests 33 to 36, events 139 to 140 and 142 to 143, the Configure state bit 8 and the pointer
// shape 13 (S2 built 30, 32 and 141). Compositor time takes requests 37 and 38 and events 144 and
// 145 (docs/design/compositor-time.md); the access lane's change shares this version. 7 is M49's
// (docs/design/screenshot.md): request 39 and event 146, the notice flag NoticeShowFolder, and the
// numbers of input injection, which has no layouts yet. 8 is M44's F1a: request 33 SetFullscreen,
// the Configure state bit 8 and the pointer shape 14 (13 went to Precise). 9 is the Task Manager's
// (D2c): request 34 and events 142 and 143. 10 is the viewer lane's: the notice flag
// NoticeShowFile. 11 is the Files app's: the clipboard kind in bits 8 to 15 of the flags of
// ClipboardSet and ClipboardData (docs/design/files-usb-ui.md P1). 12 is drag and drop: requests 45
// to 47, events 167 to 171 and the flag ClipboardDrag (docs/design/drag-and-drop.md).
// 13 is QuitRefuse, request 29, and ShellHint 4. 14 is both sets together. 15 is request 42
// DocumentDropped, event 139 OpenDocument and the app flag AppTakesDocuments
// (docs/design/open-running.md). 16 is the display modes: requests 67 to 69, events 172 and 173
// (docs/plans/a4-resolution-menu.md).
constexpr uint32_t Version = 16;

// The abstract name the compositor listens on; FEATHER_DISPLAY replaces it on both ends.
constexpr char DefaultDisplayName[] = "feather-desktop";

// The name a client connects to: `given` when it has one, else the environment's FEATHER_DISPLAY
// (`from_environment`) unless the program was started through a set-id program (`set_id`,
// issetugid), whose environment is the caller's to poison, else the default.
const char* DisplayName(const char* given, const char* from_environment, bool set_id);

constexpr uint32_t HeaderSize = 8;
constexpr uint32_t MaxMessageSize = 1024;

constexpr uint32_t AppIdLength = 64;
constexpr uint32_t TitleLength = 128;
constexpr uint32_t ErrorTextLength = 64;

constexpr uint32_t MaxClients = 32;
// Three of the 32 are for processes that hold a role (the shell, a reader, the lock's greeter), so
// hostile programs cannot keep them from connecting (I24); and no process has more than eight
// connections.
constexpr uint32_t ClientsKeptForRoles = 3;
constexpr uint32_t MaxClientsPerProcess = 8;
constexpr uint32_t MaxSurfacesPerClient = 8;
constexpr uint32_t MaxBuffersPerClient = 16;
// Popups and tooltips in one chain above a window or layer.
constexpr uint32_t MaxPopupDepth = 4;
constexpr uint32_t MaxBuffersInAll = 160;
constexpr uint32_t MaxMappedBytesPerClient = 64U * 1024 * 1024;
constexpr uint32_t MaxBufferSide = 4096;
constexpr uint32_t MaxBufferPixels = 16U * 1024 * 1024;
constexpr uint32_t MaxReadPerWake = 16U * 1024;
// A read that brought a descriptor costs the server a mapping, which a byte count does not show:
// it is charged against MaxReadPerWake as at least this much. And a client whose buffers were
// mapped for this much in one wake is not read again until the next.
constexpr uint32_t MinReadChargeWithDescriptor = 2048;
constexpr uint64_t MaxMappedPerWake = 32ULL * 1024 * 1024;
constexpr uint32_t MaxQueuedOutput = 64U * 1024;
constexpr uint32_t MaxPendingDamage = 32;

enum class Opcode : uint16_t
{
    Hello = 1,
    CreateSurface = 2,
    DestroySurface = 3,
    SetTitle = 4,
    SetSizeLimits = 5,
    CreateBuffer = 6,
    DestroyBuffer = 7,
    Attach = 8,
    Damage = 9,
    SetOpaque = 10,
    RequestFrame = 11,
    Commit = 12,
    SetPointer = 13,
    Pong = 14,
    PlacePopup = 15,

    // M42 (design 1.3 to 1.6, 1.9, 1.12): requests 16 to 47 and events 119 to 147. 48 to 55 and
    // 148 to 155 are typing's (ui-text-accessibility.md 1.11).
    MenuBegin = 16,
    MenuItem = 17,
    MenuEnd = 18,
    MenuState = 19,
    Notify = 20,
    SetLayer = 21,
    ShellFocus = 22,
    RegisterShortcut = 23,
    ShellAttach = 24,
    ShellAction = 25,
    SetIconRect = 26,
    SetLook = 27,
    SetAppFlags = 28,
    QuitRefuse = 29,
    ClipboardSet = 30,
    AppMenuChoose = 31,
    ClipboardGet = 32,
    SetFullscreen = 33,
    TasksAttach = 34,
    DocumentDropped = 42,
    Wait = 37,
    Advance = 38,
    Capture = 39,
    InjectKey = 40,
    InjectPointer = 41,
    SettingSet = 43,
    SettingValue = 44,
    DragStart = 45,
    DragAccept = 46,
    DragCancel = 47,
    // Not 48: typing keeps 48 to 55.
    DragTypes = 35,
    // From the portal only (RolePortal): the window is its Full Disk Access dialog
    // (docs/design/folder-grants.md D8).
    SetGuarded = 36,

    // The accessibility protocol, Y2 (ui-text-accessibility.md 2.3; design 1.15): requests 56 to
    // 66 and events 156 to 166. A reader's request and the relayed event are two opcodes with one
    // body (D13).
    AccessAttach = 56,
    AccessQuery = 57,
    AccessAction = 58,
    AccessHighlight = 59,
    AccessNode = 60,
    AccessChildren = 61,
    AccessString = 62,
    AccessRange = 63,
    AccessDone = 64,
    AccessEvent = 65,
    AccessAnnounce = 66,

    // The display's resolution, from the Settings role (docs/plans/a4-resolution-menu.md).
    ModesGet = 67,
    ModeSet = 68,
    ModeAnswer = 69,

    // A window asks for the raise and focus of another window of its own client.
    RaiseWindow = 70,

    Welcome = 101,
    Output = 102,
    Theme = 103,
    Configure = 104,
    Close = 105,
    Release = 106,
    Frame = 107,
    PointerEnter = 108,
    PointerLeave = 109,
    PointerMotion = 110,
    PointerButton = 111,
    PointerScroll = 112,
    KeyEnter = 113,
    KeyLeave = 114,
    Key = 115,
    Ping = 116,
    Error = 117,
    PopupDone = 118,

    MenuChosen = 119,
    LayerDone = 120,
    QuitRequested = 121,
    NotifyActivated = 122,
    SettingChanged = 123,
    OpenWindow = 124,
    Shortcut = 125,
    BackgroundPress = 126,
    ShellState = 127,
    ShellWindow = 128,
    AppMenuBegin = 129,
    AppMenuItem = 130,
    AppMenuEnd = 131,
    AppMenuState = 132,
    ShellApp = 133,
    Notification = 134,
    ShellWindowGone = 135,
    ShellAppGone = 136,
    ShellHint = 137,
    AppSetting = 138,
    OpenDocument = 139,
    ClipboardData = 141,
    TaskApp = 142,
    TaskAppGone = 143,
    Time = 144,
    Advanced = 145,
    Captured = 146,
    Injected = 147,

    AccessState = 156,
    AccessKey = 157,
    RelayAccessQuery = 158,
    RelayAccessAction = 159,
    RelayAccessNode = 160,
    RelayAccessChildren = 161,
    RelayAccessString = 162,
    RelayAccessRange = 163,
    RelayAccessDone = 164,
    RelayAccessEvent = 165,
    RelayAccessAnnounce = 166,
    DragEnter = 167,
    DragMotion = 168,
    DragLeave = 169,
    DragDrop = 170,
    DragEnd = 171,
    Modes = 172,
    ModeResult = 173,
};

struct Header
{
    uint16_t opcode;
    uint16_t size; // of the whole message, header included
    uint32_t object;
};
static_assert(sizeof(Header) == HeaderSize);
static_assert(offsetof(Header, opcode) == 0 && offsetof(Header, size) == 2 &&
              offsetof(Header, object) == 4);

constexpr uint32_t RoleWindow = 1;
constexpr uint32_t RolePopup = 2;
constexpr uint32_t RoleTooltip = 3;
// Only for a process that holds the Shell role (1.3).
constexpr uint32_t RoleLayer = 4;

// Where a popup goes relative to its anchor (PlacePopup::side, placement.h).
constexpr uint32_t SideBelow = 1;
constexpr uint32_t SideBelowRight = 2;
constexpr uint32_t SideCorner = 3;
constexpr uint32_t SideAbove = 4;
// For a dock at the side of the screen (M42 1.3): right of the anchor, left of it.
constexpr uint32_t SideRight = 5;
constexpr uint32_t SideLeft = 6;

constexpr uint32_t FormatXrgb = 1;
constexpr uint32_t FormatPremultipliedArgb = 2;

constexpr uint32_t StateFocused = 1;
constexpr uint32_t StateMaximized = 2;
// The window is in a zone: its size is the compositor's to fix, so a client does not resize
// itself. A client ignores state bits it does not know.
constexpr uint32_t StateSnapped = 4;
// The window is in the full-screen state: its size is the output's, whether or not it covers the
// bar and the dock now (that needs the focus).
constexpr uint32_t StateFullscreen = 8;

constexpr uint32_t KeyRelease = 0;
constexpr uint32_t KeyPress = 1;
constexpr uint32_t KeyRepeat = 2;

constexpr uint32_t ThemeFlagReduceMotion = 1;
// Bits 4 to 7: the keyboard layout every client types with (Keymap::Layout*); 0 is US.
constexpr uint32_t ThemeFlagLayoutShift = 4;
constexpr uint32_t ThemeFlagLayoutMask = 0xF0;

// The numbers are the protocol's own and never change; PointerId's order may.
enum class PointerShape : uint32_t
{
    Arrow = 1,
    Link = 2,
    Text = 3,
    Working = 4,
    Busy = 5,
    Move = 6,
    Moving = 7,
    ResizeVertical = 8,
    ResizeHorizontal = 9,
    ResizeNwse = 10,
    ResizeNesw = 11,
    NotAllowed = 12,
    Precise = 13,
    // No pointer at all; honoured only over a window that covers the screen (I27), else an arrow.
    None = 14,
};
// The shapes that have a drawing; None has none.
constexpr uint32_t PointerShapeCount = 13;

enum class ErrorCode : uint32_t
{
    BadMessage = 1,
    BadObject = 2,
    BadDescriptor = 3,
    LimitExceeded = 4,
    NoMemory = 5,
    BadVersion = 6,
    TooManyClients = 7,
    // A request that needs a role the client's process does not hold; the connection ends (I13).
    NotPermitted = 8,
};

// Requests with no struct below have an empty body: DestroySurface, DestroyBuffer, RequestFrame;
// events: Close, Release, PointerLeave, KeyLeave, PopupDone, and M42's LayerDone, QuitRequested,
// OpenWindow, ShellWindowGone, ShellAppGone; the requests TasksAttach, QuitRefuse,
// DocumentDropped and SetGuarded and the event TaskAppGone.

struct Hello
{
    static constexpr Opcode Op = Opcode::Hello;
    uint32_t magic;
    uint32_t version;
    char app_id[AppIdLength];
};
static_assert(sizeof(Hello) == 72 && offsetof(Hello, magic) == 0 && offsetof(Hello, version) == 4 &&
              offsetof(Hello, app_id) == 8);

struct CreateSurface
{
    static constexpr Opcode Op = Opcode::CreateSurface;
    uint32_t role;
};
static_assert(sizeof(CreateSurface) == 4 && offsetof(CreateSurface, role) == 0);

struct SetTitle
{
    static constexpr Opcode Op = Opcode::SetTitle;
    char title[TitleLength];
};
static_assert(sizeof(SetTitle) == 128 && offsetof(SetTitle, title) == 0);

struct SetSizeLimits
{
    static constexpr Opcode Op = Opcode::SetSizeLimits;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
};
static_assert(sizeof(SetSizeLimits) == 16 && offsetof(SetSizeLimits, min_width) == 0 &&
              offsetof(SetSizeLimits, min_height) == 4 && offsetof(SetSizeLimits, max_width) == 8 &&
              offsetof(SetSizeLimits, max_height) == 12);

struct CreateBuffer
{
    static constexpr Opcode Op = Opcode::CreateBuffer;
    uint32_t width;
    uint32_t height;
    uint32_t format;
};
static_assert(sizeof(CreateBuffer) == 12 && offsetof(CreateBuffer, width) == 0 &&
              offsetof(CreateBuffer, height) == 4 && offsetof(CreateBuffer, format) == 8);

struct Attach
{
    static constexpr Opcode Op = Opcode::Attach;
    uint32_t buffer; // 0 unmaps the window
};
static_assert(sizeof(Attach) == 4 && offsetof(Attach, buffer) == 0);

struct Damage
{
    static constexpr Opcode Op = Opcode::Damage;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};
static_assert(sizeof(Damage) == 16 && offsetof(Damage, x) == 0 && offsetof(Damage, y) == 4 &&
              offsetof(Damage, width) == 8 && offsetof(Damage, height) == 12);

struct SetOpaque
{
    static constexpr Opcode Op = Opcode::SetOpaque;
    int32_t x;
    int32_t y;
    int32_t width; // 0 clears
    int32_t height;
};
static_assert(sizeof(SetOpaque) == 16 && offsetof(SetOpaque, x) == 0 &&
              offsetof(SetOpaque, y) == 4 && offsetof(SetOpaque, width) == 8 &&
              offsetof(SetOpaque, height) == 12);

struct Commit
{
    static constexpr Opcode Op = Opcode::Commit;
    uint32_t serial; // the last configure serial handled
};
static_assert(sizeof(Commit) == 4 && offsetof(Commit, serial) == 0);

struct SetPointer
{
    static constexpr Opcode Op = Opcode::SetPointer;
    uint32_t shape; // a PointerShape, checked with ValidPointerShape
};
static_assert(sizeof(SetPointer) == 4 && offsetof(SetPointer, shape) == 0);

// Asks for the output's whole size (on 1) or gives it up (0); the compositor answers with
// Configure. Only a window that has the focus is taken into the state; a request of any other is
// ignored, and leaving is always allowed.
struct SetFullscreen
{
    static constexpr Opcode Op = Opcode::SetFullscreen;
    uint32_t on;
};
static_assert(sizeof(SetFullscreen) == 4 && offsetof(SetFullscreen, on) == 0);

// Raises and focuses the client's own mapped window `window` (a surface number). Only a client
// that holds the focus may ask; any other request is ignored.
struct RaiseWindow
{
    static constexpr Opcode Op = Opcode::RaiseWindow;
    uint32_t window;
    uint32_t reserved;
};
static_assert(sizeof(RaiseWindow) == 8 && offsetof(RaiseWindow, window) == 0 &&
              offsetof(RaiseWindow, reserved) == 4);

struct Pong
{
    static constexpr Opcode Op = Opcode::Pong;
    uint32_t serial;
};
static_assert(sizeof(Pong) == 4 && offsetof(Pong, serial) == 0);

struct PlacePopup
{
    static constexpr Opcode Op = Opcode::PlacePopup;
    uint32_t parent;  // a surface number of the client's own
    int32_t anchor_x; // in the parent's pixels
    int32_t anchor_y;
    int32_t anchor_width;
    int32_t anchor_height;
    uint32_t side; // a Side value, checked with ValidSide
    int32_t margin_left;
    int32_t margin_top;
    int32_t margin_right;
    int32_t margin_bottom;
};
static_assert(sizeof(PlacePopup) == 40 && offsetof(PlacePopup, parent) == 0 &&
              offsetof(PlacePopup, anchor_x) == 4 && offsetof(PlacePopup, anchor_y) == 8 &&
              offsetof(PlacePopup, anchor_width) == 12 &&
              offsetof(PlacePopup, anchor_height) == 16 && offsetof(PlacePopup, side) == 20 &&
              offsetof(PlacePopup, margin_left) == 24 && offsetof(PlacePopup, margin_top) == 28 &&
              offsetof(PlacePopup, margin_right) == 32 &&
              offsetof(PlacePopup, margin_bottom) == 36);

struct Welcome
{
    static constexpr Opcode Op = Opcode::Welcome;
    uint32_t version;
    uint32_t max_surfaces;
    uint32_t max_buffers;
    uint32_t max_buffer_side;
    uint32_t max_buffer_pixels;
    uint32_t max_mapped_bytes;
    uint32_t max_damage;
};
static_assert(sizeof(Welcome) == 28 && offsetof(Welcome, version) == 0 &&
              offsetof(Welcome, max_surfaces) == 4 && offsetof(Welcome, max_buffers) == 8 &&
              offsetof(Welcome, max_buffer_side) == 12 &&
              offsetof(Welcome, max_buffer_pixels) == 16 &&
              offsetof(Welcome, max_mapped_bytes) == 20 && offsetof(Welcome, max_damage) == 24);

struct Output
{
    static constexpr Opcode Op = Opcode::Output;
    uint32_t width;
    uint32_t height;
    uint32_t scale; // thousandths
};
static_assert(sizeof(Output) == 12 && offsetof(Output, width) == 0 &&
              offsetof(Output, height) == 4 && offsetof(Output, scale) == 8);

struct Theme
{
    static constexpr Opcode Op = Opcode::Theme;
    uint32_t theme;
    uint32_t accent;
    uint32_t flags;
};
static_assert(sizeof(Theme) == 12 && offsetof(Theme, theme) == 0 && offsetof(Theme, accent) == 4 &&
              offsetof(Theme, flags) == 8);

struct Configure
{
    static constexpr Opcode Op = Opcode::Configure;
    uint32_t serial;
    uint32_t width; // 0 for the client's choice
    uint32_t height;
    uint32_t state;
};
static_assert(sizeof(Configure) == 16 && offsetof(Configure, serial) == 0 &&
              offsetof(Configure, width) == 4 && offsetof(Configure, height) == 8 &&
              offsetof(Configure, state) == 12);

struct Frame
{
    static constexpr Opcode Op = Opcode::Frame;
    uint32_t time; // ms
};
static_assert(sizeof(Frame) == 4 && offsetof(Frame, time) == 0);

struct PointerEnter
{
    static constexpr Opcode Op = Opcode::PointerEnter;
    int32_t x;
    int32_t y;
};
static_assert(sizeof(PointerEnter) == 8 && offsetof(PointerEnter, x) == 0 &&
              offsetof(PointerEnter, y) == 4);

struct PointerMotion
{
    static constexpr Opcode Op = Opcode::PointerMotion;
    int32_t x;
    int32_t y;
    uint32_t time;
};
static_assert(sizeof(PointerMotion) == 12 && offsetof(PointerMotion, x) == 0 &&
              offsetof(PointerMotion, y) == 4 && offsetof(PointerMotion, time) == 8);

struct PointerButton
{
    static constexpr Opcode Op = Opcode::PointerButton;
    uint32_t button;
    uint32_t pressed;
    uint32_t time;
    uint32_t modifiers;
};
static_assert(sizeof(PointerButton) == 16 && offsetof(PointerButton, button) == 0 &&
              offsetof(PointerButton, pressed) == 4 && offsetof(PointerButton, time) == 8 &&
              offsetof(PointerButton, modifiers) == 12);

struct PointerScroll
{
    static constexpr Opcode Op = Opcode::PointerScroll;
    int32_t horizontal;
    int32_t vertical;
    uint32_t time;
};
static_assert(sizeof(PointerScroll) == 12 && offsetof(PointerScroll, horizontal) == 0 &&
              offsetof(PointerScroll, vertical) == 4 && offsetof(PointerScroll, time) == 8);

struct KeyEnter
{
    static constexpr Opcode Op = Opcode::KeyEnter;
    uint32_t modifiers;
};
static_assert(sizeof(KeyEnter) == 4 && offsetof(KeyEnter, modifiers) == 0);

struct Key
{
    static constexpr Opcode Op = Opcode::Key;
    uint32_t code;
    uint32_t kind; // KeyRelease, KeyPress or KeyRepeat
    uint32_t modifiers;
    uint32_t time;
};
static_assert(sizeof(Key) == 16 && offsetof(Key, code) == 0 && offsetof(Key, kind) == 4 &&
              offsetof(Key, modifiers) == 8 && offsetof(Key, time) == 12);

struct Ping
{
    static constexpr Opcode Op = Opcode::Ping;
    uint32_t serial;
};
static_assert(sizeof(Ping) == 4 && offsetof(Ping, serial) == 0);

struct Error
{
    static constexpr Opcode Op = Opcode::Error;
    uint32_t code; // an ErrorCode
    char text[ErrorTextLength];
};
static_assert(sizeof(Error) == 68 && offsetof(Error, code) == 0 && offsetof(Error, text) == 4);

// M42's, Y2's, compositor time's and capture's bodies, which need Opcode and the constants above
// and open the namespace again.
} // namespace FeatherOS::Desktop::Wire

#include "user/desktop/wire/shell_messages.h"
#include "user/desktop/wire/access_messages.h"
#include "user/desktop/wire/clipboard_messages.h"
#include "user/desktop/wire/drag_messages.h"
#include "user/desktop/wire/time_messages.h"
#include "user/desktop/wire/capture_messages.h"
#include "user/desktop/wire/inject_messages.h"
#include "user/desktop/wire/display_messages.h"

namespace FeatherOS::Desktop::Wire
{

enum class Direction : uint8_t
{
    Requests,
    Events,
};

// What a message's object field must hold: 0, or a surface or buffer number other than 0.
enum class ObjectRule : uint8_t
{
    None,
    Numbered,
};

struct Layout
{
    Opcode opcode;
    Direction direction;
    ObjectRule object;
    uint16_t body_size;
    uint16_t string_offset; // of the one fixed string in the body, if string_length is not 0
    uint16_t string_length;
};

// The decoded form of one message. The member that holds the body is the one named by opcode.
// Exactly one of `grant` (a portal drop number) and `text` (a path or note) is set.
constexpr size_t OpenDocumentTextLength = 248;
struct OpenDocument
{
    static constexpr Opcode Op = Opcode::OpenDocument;
    uint32_t grant;
    uint32_t reserved;
    char text[OpenDocumentTextLength];
};
static_assert(sizeof(OpenDocument) == 256 && offsetof(OpenDocument, grant) == 0 &&
              offsetof(OpenDocument, reserved) == 4 && offsetof(OpenDocument, text) == 8);

union Body
{
    OpenDocument open_document;
    Hello hello;
    CreateSurface create_surface;
    SetTitle set_title;
    SetSizeLimits set_size_limits;
    CreateBuffer create_buffer;
    Attach attach;
    Damage damage;
    SetOpaque set_opaque;
    Commit commit;
    SetPointer set_pointer;
    SetFullscreen set_fullscreen;
    RaiseWindow raise_window;
    Pong pong;
    PlacePopup place_popup;
    Welcome welcome;
    Output output;
    Theme theme;
    Configure configure;
    Frame frame;
    PointerEnter pointer_enter;
    PointerMotion pointer_motion;
    PointerButton pointer_button;
    PointerScroll pointer_scroll;
    KeyEnter key_enter;
    Key key;
    Ping ping;
    Error error;
    MenuBegin menu_begin;
    MenuItem menu_item;
    MenuEnd menu_end;
    MenuState menu_state;
    Notify notify;
    SetLayer set_layer;
    ShellFocus shell_focus;
    RegisterShortcut register_shortcut;
    ShellAttach shell_attach;
    ShellAction shell_action;
    SetIconRect set_icon_rect;
    SetLook set_look;
    SetAppFlags set_app_flags;
    AppMenuChoose app_menu_choose;
    SettingSet setting_set;
    ClipboardSet clipboard_set;
    ClipboardGet clipboard_get;
    DragStart drag_start;
    DragAccept drag_accept;
    DragCancel drag_cancel;
    DragTypes drag_types;
    DragEnter drag_enter;
    DragMotion drag_motion;
    DragLeave drag_leave;
    DragDrop drag_drop;
    DragEnd drag_end;
    SettingValue setting_value;
    MenuChosen menu_chosen;
    NotifyActivated notify_activated;
    Shortcut shortcut;
    BackgroundPress background_press;
    ShellState shell_state;
    ShellWindow shell_window;
    ShellApp shell_app;
    TaskApp task_app;
    ShellHint shell_hint;
    AccessAttach access_attach;
    AccessQuery access_query;
    AccessAction access_action;
    AccessHighlight access_highlight;
    AccessNode access_node;
    AccessChildren access_children;
    AccessString access_string;
    AccessRange access_range;
    AccessDone access_done;
    AccessEvent access_event;
    AccessAnnounce access_announce;
    AccessState access_state;
    AccessKey access_key;
    Wait wait;
    Advance advance;
    Time time;
    Advanced advanced;
    Capture capture;
    Captured captured;
    InjectKey inject_key;
    InjectPointer inject_pointer;
    Injected injected;
    ModeSet mode_set;
    ModeAnswer mode_answer;
    Modes modes;
    ModeResult mode_result;
};

struct Message
{
    Opcode opcode;
    uint32_t object;
    Body body;
};

// The opcode's layout, or nullptr for an opcode no version of the protocol has.
const Layout* FindLayout(uint16_t opcode);

// A whole message's size: 8 to MaxMessageSize and a multiple of 4.
bool ValidFrameSize(uint32_t size);

// A fixed string field: a zero somewhere in it, every byte after the first zero also zero, and the
// bytes before the zero valid UTF-8 (shortest forms only, no surrogates, nothing above U+10FFFF,
// no truncated sequence).
bool ValidString(const char* field, size_t length);

// Copies text into a fixed string field, cutting it at a character boundary so the result is valid
// and zero-terminated, and zeroing the rest. Text that is not valid UTF-8 is cut before the first
// bad byte.
void CopyString(char* field, size_t length, const char* text);

// Everything about a body that the decoder and the encoder both require: its size, the object
// rule and the string. body points at body_size bytes, or is null for a layout with none.
bool ValidBody(const Layout& layout, uint32_t object, const uint8_t* body, size_t body_size);

bool ValidUtf8(const char* bytes, size_t length);

// 1 to 4 for the valid sequence at bytes, 0 for a bad or cut one; Utf8CodePoint reads such a
// sequence.
size_t Utf8SequenceLength(const char* bytes, size_t available);
uint32_t Utf8CodePoint(const char* bytes, size_t length);

// Characters that turn text around or draw nothing: U+202A to U+202E, U+2066 to U+2069, U+200B,
// U+200E, U+200F, U+061C, U+2028, U+2029 and U+FEFF. U+200C and U+200D join letters and stay.
// ValidDisplayString does not refuse them: a title from a right-to-left file must not end an app,
// and the shell draws such text through Foreign. Names in the registry and Clean* do.
bool IsDirectionOrInvisible(uint32_t code_point);

// Spaces that show nothing: U+0020, U+00A0, U+1680, U+2000 to U+200A, U+202F, U+205F, U+3000.
bool IsBlank(uint32_t code_point);

bool ValidDisplayString(const char* field, size_t length, bool allow_tab, bool allow_newline);

bool ValidPointerShape(uint32_t shape);
// Any role a CreateSurface may name; RoleLayer needs the Shell role besides.
bool ValidRole(uint32_t role);
bool ValidSide(uint32_t side);
bool ValidBufferFormat(uint32_t format);

// What a read of `bytes` bytes that came with `descriptors` descriptors counts against the
// client's MaxReadPerWake.
size_t ReadCharge(size_t bytes, size_t descriptors);

// A buffer's width and height are inside the limits (1.5); bytes gets width * height * 4.
bool BufferBytes(uint32_t width, uint32_t height, uint64_t* bytes);

} // namespace FeatherOS::Desktop::Wire

#endif
