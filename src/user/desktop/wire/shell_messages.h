#ifndef FEATHEROS_USER_DESKTOP_WIRE_SHELL_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_SHELL_MESSAGES_H

// The bodies of M42's part of the window protocol (design 1.3 to 1.6, 1.9, 1.12). Included by
// messages.h after Opcode and the constants it uses, and by nothing else.
//
// A body that travels in both directions (a menu list from an app to the compositor and on to the
// shell) is one struct with two opcodes: Op is the request's, EventOp the event's. The decoder of
// the other direction refuses each (D13). Which requests need which role is the server's rule.
//
// Messages with no body: the events LayerDone, QuitRequested, OpenWindow, ShellWindowGone and
// ShellAppGone, the requests TasksAttach and QuitRefuse and the event
// TaskAppGone.

#include "user/desktop/wire/glyphs.h"

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t MaxMenus = 12;
constexpr uint32_t MaxMenuItems = 256;
constexpr uint32_t MenuTextLength = 96;
constexpr uint32_t NoticeTextLength = 384;
constexpr uint32_t SettingTextLength = 512;
constexpr uint32_t MaxShortcuts = 32;
constexpr uint32_t MaxIconRects = 32;
constexpr uint32_t MaxLayerExclusive = 256;
constexpr uint32_t MaxPendingSettings = 8;
constexpr uint32_t SettingsPerSecond = 16;
constexpr int64_t SettingAnswerMs = 2000;
constexpr uint32_t MaxSettingKey = 64;
// Notify (1.9): a client's burst and then its steady rate, and what the server keeps for a shell
// that is slow or away.
constexpr uint32_t NoticeBurst = 8;
constexpr uint32_t NoticesPerSecond = 4;
constexpr uint32_t MaxPendingNotices = 32;
constexpr uint32_t MaxShellSurfaces = 16;
constexpr uint32_t MaxShellBuffers = 32;
constexpr uint32_t MaxShellMappedBytes = 64U * 1024 * 1024;
// The process granted the Lock role (M43 1.2): a greeter's few surfaces and buffers.
constexpr uint32_t MaxLockSurfaces = 8;
constexpr uint32_t MaxLockBuffers = 16;
constexpr uint32_t MaxLockMappedBytes = 16U * 1024 * 1024;

// The compositor's own counts, which SetLook is checked against.
constexpr uint32_t ThemeCount = 8;
constexpr uint32_t AccentCount = 8;
constexpr uint32_t MaxWorkspaces = 9;
constexpr int32_t MaxPointerSize = 128;

// SetLayer::layer, the prototype's z-index order from the bottom (1.3).
constexpr uint32_t LayerDesktop = 1;
constexpr uint32_t LayerDock = 2;
constexpr uint32_t LayerBar = 3;
constexpr uint32_t LayerPopover = 4;
constexpr uint32_t LayerNotice = 5;
constexpr uint32_t LayerModal = 6;
// The lock screen's, for the process granted the Lock role alone (M43 1.2).
constexpr uint32_t LayerLock = 7;

constexpr uint32_t EdgeLeft = 1;
constexpr uint32_t EdgeTop = 2;
constexpr uint32_t EdgeRight = 4;
constexpr uint32_t EdgeBottom = 8;

constexpr uint32_t KeyboardNever = 0;
constexpr uint32_t KeyboardOnDemand = 1; // with a popup or ShellFocus
constexpr uint32_t KeyboardWhileMapped = 2;

constexpr uint32_t LayerDismissable = 1;
constexpr uint32_t LayerNoInput = 2;
constexpr uint32_t LayerScrim = 4;
constexpr uint32_t LayerHidesInViews = 8;

constexpr uint32_t MenuKindItem = 0;
constexpr uint32_t MenuKindSeparator = 1;
constexpr uint32_t MenuKindHeader = 2;

constexpr uint32_t MenuEnabled = 1;
constexpr uint32_t MenuCheck = 2;
constexpr uint32_t MenuChecked = 4;

constexpr uint32_t NoticeReplaces = 1; // the app's notification of the same id
constexpr uint32_t NoticeShowFolder = 2;
// With NoticeShowFolder: the text after the first line is the saved file's base name.
constexpr uint32_t NoticeShowFile = 4;

// RegisterShortcut: the modifiers beside Super, and its flags.
constexpr uint32_t ModShift = 1;
constexpr uint32_t ModControl = 2;
constexpr uint32_t ModAlt = 4;
constexpr uint32_t ShortcutInDialog = 1;
constexpr uint32_t MaxKeyCode = 0x2FF;

constexpr uint32_t LookReduceMotion = 1;
constexpr uint32_t LookButtonsRight = 2;
constexpr uint32_t LookPlainWallpaper = 4;
constexpr uint32_t LookScrollTraditional = 8;
// Bits 4 to 7 of SetLook.flags: the layout (Keymap::Layout*, 0 is US). Bits 8 to 15: the key repeat
// delay in tens of milliseconds; bits 16 to 23: its rate in keys a second. 0 in either keeps the
// keyboard's own repeat.
constexpr uint32_t LookLayoutShift = 4;
constexpr uint32_t LookLayoutMask = 0xF0;
constexpr uint32_t LookRepeatDelayShift = 8;
constexpr uint32_t LookRepeatRateShift = 16;
constexpr uint32_t LookSwapButtons = 1U << 24;    // the right button is the primary one
constexpr uint32_t LookNoSnapping = 1U << 25;     // a title drag to an edge does not snap
constexpr uint32_t LookWrapWorkspaces = 1U << 26; // stepping past the last desk goes to the first
// Bits 27 and 28: the screen goes black after this many 5-minute steps without input (0 never).
constexpr uint32_t LookScreenOffShift = 27;
constexpr uint32_t LookScreenOffMask = 3;
constexpr uint32_t ScreenOffStepSeconds = 300;
constexpr uint32_t MinRepeatDelayMs = 100;
constexpr uint32_t DefaultRepeatDelayMs = 500;
constexpr uint32_t MaxRepeatDelayMs = 2000;
constexpr uint32_t MinRepeatRate = 1;
constexpr uint32_t DefaultRepeatRate = 25;
constexpr uint32_t MaxRepeatRate = 60;
// Percent of the device's movement; 0 on the wire is the default.
constexpr uint32_t MinPointerSpeed = 25;
constexpr uint32_t DefaultPointerSpeed = 100;
constexpr uint32_t MaxPointerSpeed = 400;
constexpr uint32_t MinIdleSeconds = 60;
constexpr uint32_t MaxIdleSeconds = 1800;

constexpr uint32_t AppOpensWindows = 1;
constexpr uint32_t AppQuitsWithLastWindow = 2;
// The app takes OpenDocument events.
constexpr uint32_t AppTakesDocuments = 4;

// ShellState::flags
constexpr uint32_t ShellViewOpen = 1;
constexpr uint32_t ShellLocked = 2;
constexpr uint32_t ShellReaderAttached = 4;
// ShellWindow::flags
constexpr uint32_t ShellWindowFocused = 1;
constexpr uint32_t ShellWindowMinimized = 2;
constexpr uint32_t ShellWindowVisible = 4;
// ShellApp::flags
constexpr uint32_t ShellAppUnresponsive = 1;
constexpr uint32_t ShellAppOpensWindows = 2;
constexpr uint32_t ShellAppLaunched = 4;
constexpr uint32_t ShellAppQuitsWithLastWindow = 8;
constexpr uint32_t ShellAppHasMenus = 16;
constexpr uint32_t ShellAppAttention = 32;

// ShellAction::action (1.5); `value` is a Wm::Zone (0 to 7, 0 restores) for Snap and a workspace
// from 1 for the four that name one.
constexpr uint32_t MaxSnapZone = 7;
constexpr uint32_t ActionActivate = 1;
constexpr uint32_t ActionMinimize = 2;
constexpr uint32_t ActionRestore = 3;
constexpr uint32_t ActionClose = 4;
constexpr uint32_t ActionSnap = 5;
constexpr uint32_t ActionMoveToWorkspace = 6;
constexpr uint32_t ActionSetWorkspace = 7;
constexpr uint32_t ActionSetWorkspaceCount = 8;
constexpr uint32_t ActionShowDesktop = 9;
constexpr uint32_t ActionSwitcher = 10;
constexpr uint32_t ActionOverview = 11;
constexpr uint32_t ActionWindowMenu = 12;
constexpr uint32_t ActionOpenWindow = 20;
constexpr uint32_t ActionQuit = 21;
constexpr uint32_t ActionForceQuit = 22;
constexpr uint32_t ActionHideApp = 23;
// A click on a toast: `app` and `value`, the notification's id, which the app is sent as
// NotifyActivated.
constexpr uint32_t ActionNotifyActivated = 24;
// Lock the screen, as Super+L does (M43 D5).
constexpr uint32_t ActionLock = 25;
// Remove workspace `value`: its windows go to the one before it (the next, for the first).
constexpr uint32_t ActionRemoveWorkspace = 26;

// ShellHint::kind
constexpr uint32_t HintNoWindows = 1;
constexpr uint32_t HintMovedToWorkspace = 2;
constexpr uint32_t HintAppEndedBadly = 3;
constexpr uint32_t HintQuitRefused = 4; // the end of the session was cancelled; value: the app
// Before HintAppEndedBadly; value: the exit status, or 128 plus the signal.
constexpr uint32_t HintAppStatus = 5;

struct MenuBegin // object 0
{
    static constexpr Opcode Op = Opcode::MenuBegin;
    static constexpr Opcode EventOp = Opcode::AppMenuBegin; // object: the app
    uint32_t serial;
    uint32_t count; // of MenuItem messages that follow, at most MaxMenuItems
};
static_assert(sizeof(MenuBegin) == 8 && offsetof(MenuBegin, serial) == 0 &&
              offsetof(MenuBegin, count) == 4);

// menu 0 is a title in the bar, numbered 1 to 12 in order; else the title's number. text is
// `label` or `label\tshortcut` (D14).
struct MenuItem
{
    static constexpr Opcode Op = Opcode::MenuItem;
    static constexpr Opcode EventOp = Opcode::AppMenuItem;
    uint32_t serial;
    uint32_t index;
    uint32_t menu;
    uint32_t kind;
    uint32_t flags;
    uint32_t id;
    uint32_t glyph; // a wire glyph number, 0 for none
    char text[MenuTextLength];
};
static_assert(sizeof(MenuItem) == 124 && offsetof(MenuItem, serial) == 0 &&
              offsetof(MenuItem, index) == 4 && offsetof(MenuItem, menu) == 8 &&
              offsetof(MenuItem, kind) == 12 && offsetof(MenuItem, flags) == 16 &&
              offsetof(MenuItem, id) == 20 && offsetof(MenuItem, glyph) == 24 &&
              offsetof(MenuItem, text) == 28);

struct MenuEnd
{
    static constexpr Opcode Op = Opcode::MenuEnd;
    static constexpr Opcode EventOp = Opcode::AppMenuEnd;
    uint32_t serial;
};
static_assert(sizeof(MenuEnd) == 4 && offsetof(MenuEnd, serial) == 0);

struct MenuState
{
    static constexpr Opcode Op = Opcode::MenuState;
    static constexpr Opcode EventOp = Opcode::AppMenuState;
    uint32_t serial;
    uint32_t id;
    uint32_t flags;
};
static_assert(sizeof(MenuState) == 12 && offsetof(MenuState, serial) == 0 &&
              offsetof(MenuState, id) == 4 && offsetof(MenuState, flags) == 8);

// The title is the first line, the body the rest (D14).
struct Notify // object 0; as Notification, object: the app
{
    static constexpr Opcode Op = Opcode::Notify;
    static constexpr Opcode EventOp = Opcode::Notification;
    uint32_t id;
    uint32_t glyph;
    uint32_t flags; // NoticeReplaces
    char text[NoticeTextLength];
};
static_assert(sizeof(Notify) == 396 && offsetof(Notify, id) == 0 && offsetof(Notify, glyph) == 4 &&
              offsetof(Notify, flags) == 8 && offsetof(Notify, text) == 12);

struct SetLayer // object: the layer surface
{
    static constexpr Opcode Op = Opcode::SetLayer;
    uint32_t layer;     //  1 Desktop 2 Dock 3 Bar 4 Popover 5 Notice 6 Modal
    uint32_t edges;     //  1 left 2 top 4 right 8 bottom; none on an axis: centred
    int32_t margin[4];  //  left, top, right, bottom: the box from its edges
    int32_t inset[4];   //  the shadow's part of the buffer; the box is the rest
    uint32_t exclusive; //  pixels taken from the work area on the one edge of `edges`
    uint32_t keyboard;  //  0 never 1 with a popup or ShellFocus 2 while mapped
    uint32_t flags;     //  LayerDismissable, LayerNoInput, LayerScrim, LayerHidesInViews
    uint32_t scrim;     //  0xAARRGGBB, premultiplied by the compositor; 0 without LayerScrim
};
static_assert(sizeof(SetLayer) == 56 && offsetof(SetLayer, layer) == 0 &&
              offsetof(SetLayer, edges) == 4 && offsetof(SetLayer, margin) == 8 &&
              offsetof(SetLayer, inset) == 24 && offsetof(SetLayer, exclusive) == 40 &&
              offsetof(SetLayer, keyboard) == 44 && offsetof(SetLayer, flags) == 48 &&
              offsetof(SetLayer, scrim) == 52);

struct ShellFocus // object: a layer with keyboard 1
{
    static constexpr Opcode Op = Opcode::ShellFocus;
    uint32_t focus; // 0 or 1
};
static_assert(sizeof(ShellFocus) == 4 && offsetof(ShellFocus, focus) == 0);

struct RegisterShortcut // object 0
{
    static constexpr Opcode Op = Opcode::RegisterShortcut;
    uint32_t id;        // the shell's number
    uint32_t code;      // Linux key code
    uint32_t modifiers; // beside Super: ModShift, ModControl, ModAlt
    uint32_t flags;     // ShortcutInDialog
};
static_assert(sizeof(RegisterShortcut) == 16 && offsetof(RegisterShortcut, id) == 0 &&
              offsetof(RegisterShortcut, code) == 4 && offsetof(RegisterShortcut, modifiers) == 8 &&
              offsetof(RegisterShortcut, flags) == 12);

struct ShellAttach // object 0
{
    static constexpr Opcode Op = Opcode::ShellAttach;
    uint32_t flags; // 0
};
static_assert(sizeof(ShellAttach) == 4 && offsetof(ShellAttach, flags) == 0);

struct ShellAction // object 0
{
    static constexpr Opcode Op = Opcode::ShellAction;
    uint32_t action;
    uint32_t window;
    uint32_t app;
    uint32_t value;
};
static_assert(sizeof(ShellAction) == 16 && offsetof(ShellAction, action) == 0 &&
              offsetof(ShellAction, window) == 4 && offsetof(ShellAction, app) == 8 &&
              offsetof(ShellAction, value) == 12);

struct SetIconRect // object 0
{
    static constexpr Opcode Op = Opcode::SetIconRect;
    uint32_t app;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};
static_assert(sizeof(SetIconRect) == 20 && offsetof(SetIconRect, app) == 0 &&
              offsetof(SetIconRect, x) == 4 && offsetof(SetIconRect, y) == 8 &&
              offsetof(SetIconRect, width) == 12 && offsetof(SetIconRect, height) == 16);

struct SetLook // object 0
{
    static constexpr Opcode Op = Opcode::SetLook;
    uint32_t theme;
    uint32_t accent;
    uint32_t flags; // LookReduceMotion, LookButtonsRight, LookPlainWallpaper, LookScrollTraditional
                    // and the fields below
    uint32_t workspace_count;
    uint32_t pointer_size;
    uint32_t pointer_speed;
    uint32_t idle_seconds; // 0 off, else MinIdleSeconds to MaxIdleSeconds
};
static_assert(sizeof(SetLook) == 28 && offsetof(SetLook, theme) == 0 &&
              offsetof(SetLook, accent) == 4 && offsetof(SetLook, flags) == 8 &&
              offsetof(SetLook, workspace_count) == 12 && offsetof(SetLook, pointer_size) == 16 &&
              offsetof(SetLook, pointer_speed) == 20 && offsetof(SetLook, idle_seconds) == 24);

struct SetAppFlags // object 0
{
    static constexpr Opcode Op = Opcode::SetAppFlags;
    uint32_t flags; // AppOpensWindows, AppQuitsWithLastWindow
};
static_assert(sizeof(SetAppFlags) == 4 && offsetof(SetAppFlags, flags) == 0);

struct AppMenuChoose // object 0, from the shell
{
    static constexpr Opcode Op = Opcode::AppMenuChoose;
    uint32_t app;
    uint32_t serial;
    uint32_t id;
};
static_assert(sizeof(AppMenuChoose) == 12 && offsetof(AppMenuChoose, app) == 0 &&
              offsetof(AppMenuChoose, serial) == 4 && offsetof(AppMenuChoose, id) == 8);

// text is `key=value` (set) or `key` (ask). From a client with the Settings role (object 0) to the
// shell (AppSetting, object: the app, serial: the compositor's number for the ask, not the
// client's); the shell answers SettingValue with that number (0 for a change of its own), and
// every Settings client gets it as SettingChanged, with its own serial for the asker and 0 for the
// rest. An empty value after `=` is "refused" (M44 1.6).
struct SettingSet
{
    static constexpr Opcode Op = Opcode::SettingSet;
    static constexpr Opcode EventOp = Opcode::AppSetting;
    uint32_t serial;
    char text[SettingTextLength];
};
static_assert(sizeof(SettingSet) == 516 && offsetof(SettingSet, serial) == 0 &&
              offsetof(SettingSet, text) == 4);

struct SettingValue
{
    static constexpr Opcode Op = Opcode::SettingValue;
    static constexpr Opcode EventOp = Opcode::SettingChanged;
    uint32_t serial;
    char text[SettingTextLength];
};
static_assert(sizeof(SettingValue) == 516 && offsetof(SettingValue, serial) == 0 &&
              offsetof(SettingValue, text) == 4);

struct MenuChosen // object 0
{
    static constexpr Opcode Op = Opcode::MenuChosen;
    uint32_t serial;
    uint32_t id;
};
static_assert(sizeof(MenuChosen) == 8 && offsetof(MenuChosen, serial) == 0 &&
              offsetof(MenuChosen, id) == 4);

struct NotifyActivated // object 0
{
    static constexpr Opcode Op = Opcode::NotifyActivated;
    uint32_t id;
};
static_assert(sizeof(NotifyActivated) == 4 && offsetof(NotifyActivated, id) == 0);

struct Shortcut // object 0
{
    static constexpr Opcode Op = Opcode::Shortcut;
    uint32_t id;
    uint32_t time;
};
static_assert(sizeof(Shortcut) == 8 && offsetof(Shortcut, id) == 0 &&
              offsetof(Shortcut, time) == 4);

struct BackgroundPress // object 0
{
    static constexpr Opcode Op = Opcode::BackgroundPress;
    int32_t x;
    int32_t y;
    uint32_t button;
    uint32_t modifiers;
};
static_assert(sizeof(BackgroundPress) == 16 && offsetof(BackgroundPress, x) == 0 &&
              offsetof(BackgroundPress, y) == 4 && offsetof(BackgroundPress, button) == 8 &&
              offsetof(BackgroundPress, modifiers) == 12);

struct ShellState // object 0
{
    static constexpr Opcode Op = Opcode::ShellState;
    uint32_t output_width;
    uint32_t output_height;
    int32_t area_x;
    int32_t area_y;
    int32_t area_width;
    int32_t area_height;
    uint32_t workspace;
    uint32_t workspace_count;
    uint32_t focused_window;
    uint32_t focused_app;
    uint32_t flags; // ShellViewOpen, ShellLocked, ShellReaderAttached
};
static_assert(sizeof(ShellState) == 44 && offsetof(ShellState, output_width) == 0 &&
              offsetof(ShellState, output_height) == 4 && offsetof(ShellState, area_x) == 8 &&
              offsetof(ShellState, area_y) == 12 && offsetof(ShellState, area_width) == 16 &&
              offsetof(ShellState, area_height) == 20 && offsetof(ShellState, workspace) == 24 &&
              offsetof(ShellState, workspace_count) == 28 &&
              offsetof(ShellState, focused_window) == 32 &&
              offsetof(ShellState, focused_app) == 36 && offsetof(ShellState, flags) == 40);

struct ShellWindow // object: the window's SurfaceId
{
    static constexpr Opcode Op = Opcode::ShellWindow;
    uint32_t app;
    uint32_t flags; // ShellWindowFocused, ShellWindowMinimized, ShellWindowVisible
    uint32_t workspace;
    uint32_t zone;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    uint32_t order; // 0 is the top
    char title[TitleLength];
};
static_assert(sizeof(ShellWindow) == 164 && offsetof(ShellWindow, app) == 0 &&
              offsetof(ShellWindow, flags) == 4 && offsetof(ShellWindow, workspace) == 8 &&
              offsetof(ShellWindow, zone) == 12 && offsetof(ShellWindow, x) == 16 &&
              offsetof(ShellWindow, y) == 20 && offsetof(ShellWindow, width) == 24 &&
              offsetof(ShellWindow, height) == 28 && offsetof(ShellWindow, order) == 32 &&
              offsetof(ShellWindow, title) == 36);

struct ShellApp // object: the app's ClientId
{
    static constexpr Opcode Op = Opcode::ShellApp;
    uint32_t process_low; // for display only
    uint32_t process_high;
    uint32_t flags; // ShellAppUnresponsive ... ShellAppAttention
    uint32_t windows;
    char app_id[AppIdLength];
};
static_assert(sizeof(ShellApp) == 80 && offsetof(ShellApp, process_low) == 0 &&
              offsetof(ShellApp, process_high) == 4 && offsetof(ShellApp, flags) == 8 &&
              offsetof(ShellApp, windows) == 12 && offsetof(ShellApp, app_id) == 16);

// What the Tasks role is told of an app (design M44 1.7, D35): the app's name, whether it was
// launched by `desktop`, and "not responding". No window, no title and no count of them (I24).
// `windows` is zero.
constexpr uint32_t TaskAppFlagsAllowed = ShellAppUnresponsive | ShellAppLaunched;
struct TaskApp // object: the app's ClientId
{
    static constexpr Opcode Op = Opcode::TaskApp;
    uint32_t process_low;
    uint32_t process_high;
    uint32_t flags; // ShellAppUnresponsive, ShellAppLaunched
    uint32_t windows;
    char app_id[AppIdLength];
};
static_assert(sizeof(TaskApp) == sizeof(ShellApp) && offsetof(TaskApp, process_low) == 0 &&
              offsetof(TaskApp, process_high) == 4 && offsetof(TaskApp, flags) == 8 &&
              offsetof(TaskApp, windows) == 12 && offsetof(TaskApp, app_id) == 16);

struct ShellHint // object 0
{
    static constexpr Opcode Op = Opcode::ShellHint;
    uint32_t kind;
    uint32_t value;
};
static_assert(sizeof(ShellHint) == 8 && offsetof(ShellHint, kind) == 0 &&
              offsetof(ShellHint, value) == 4);

// Text is data, often a file name: the toolkit's SetMenuBar and Notify clean it before they send so
// that no program is ended for one. The server does not clean; it ends a client that sends what
// the checks below refuse. What a clean string holds: valid UTF-8 in a field that ends in a zero
// and is zero after it, controls and bidi characters replaced or dropped, a placeholder space for
// what would be empty or start with a tab.
void CleanDisplayString(char* field, size_t length, bool allow_tab, bool allow_newline);
void CleanMenuItem(MenuItem* item);
void CleanNotify(Notify* notify);

bool ValidMenuFlags(uint32_t flags);
bool ValidMenuBegin(const MenuBegin& begin);
bool ValidMenuItem(const MenuItem& item);
bool ValidMenuState(const MenuState& state);
bool ValidNotify(const Notify& notify);
bool ValidLayer(const SetLayer& layer);
bool ValidShellFocus(const ShellFocus& focus);
bool ValidShortcut(const RegisterShortcut& shortcut);
bool ValidShellAction(const ShellAction& action);
bool ValidSetIconRect(const SetIconRect& rect);
bool ValidSetLook(const SetLook& look);
bool ValidSetAppFlags(const SetAppFlags& flags);
bool ValidSetting(const SettingSet& setting);
bool ValidSettingValue(const SettingValue& value);

bool ValidNoticeText(const char* field, size_t length);

} // namespace FeatherOS::Desktop::Wire

#endif
