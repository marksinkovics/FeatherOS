#ifndef FEATHEROS_USER_DESKTOP_SHELL_DOCK_MODEL_H
#define FEATHEROS_USER_DESKTOP_SHELL_DOCK_MODEL_H

#include "user/desktop/client/shell.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

constexpr size_t MaxPinned = 16;
// A launched app that has not connected after this long stops counting as starting.
constexpr int64_t DockStartingMs = 10000;
constexpr size_t NoItem = static_cast<size_t>(-1);

constexpr int32_t DockSizeMin = 32;
constexpr int32_t DockSizeMax = 64;
constexpr int32_t DockSizeDefault = 44;
// The prototype's #dock and .dsep (M42 1.7): box border 1, padding 5, gap 4, margin 6 from the
// edge; a separator is 1 wide with 2 either side.
constexpr int32_t DockBorder = 1;
constexpr int32_t DockPadding = 5;
constexpr int32_t DockGap = 4;
constexpr int32_t DockMargin = 6;
constexpr int32_t DockSeparatorWidth = 1;
constexpr int32_t DockSeparatorMargin = 2;
constexpr int32_t DockShadowAllowance = 18; // the layer's exclusive zone is size + this

// The box's longest side on a screen of `output_length`: the prototype's max-width.
constexpr int32_t DockAvailable(int32_t output_length, int32_t scale = 1000)
{
    return output_length - 2 * (DockMargin * scale / 1000);
}

// The order of the settings key `dock.position`'s names (bottom left right).
enum class DockPosition : uint8_t
{
    Bottom,
    Left,
    Right,
};

constexpr bool IsVertical(DockPosition position)
{
    return position != DockPosition::Bottom;
}

// A side dock is centred on the screen, so it keeps clear of the bar at the top on both ends.
constexpr int32_t DockAvailableVertical(int32_t output_height, int32_t bar_height,
                                        int32_t scale = 1000)
{
    return output_height - 2 * ((bar_height + DockMargin) * scale / 1000);
}

enum class DockKind : uint8_t
{
    App,
    Separator,
    Trash,
};

enum class DockDot : uint8_t
{
    None,
    Running,
    Focused,
    Minimized, // every window of the item
};

struct DockWindow
{
    uint32_t id = 0;
    uint32_t app = 0;
    uint32_t flags = 0;
    uint32_t workspace = 0;
    uint32_t order = 0; // 0 is the top
    std::string title;
};

// An item's key is (launched, id) (D10): a program that was not launched never joins the item of
// a registered app of the same id, however it names itself.
struct DockItem
{
    DockKind kind = DockKind::App;
    bool launched = true;
    std::string id;
    std::string name;
    uint32_t glyph = 0;
    uint32_t color = 0;
    bool registered = false;
    bool pinned = false;
    bool running = false;
    bool starting = false;
    bool unresponsive = false;
    uint32_t open_app = 0; // the first app that opens windows on request, or 0
    DockDot dot = DockDot::None;
    std::vector<uint32_t> apps;      // connection numbers, lowest first
    std::vector<uint32_t> hung;      // those that do not answer
    std::vector<DockWindow> windows; // topmost first
};

enum class DockMenuKind : uint8_t
{
    Show,
    Open,
    Window,
    Separator,
    KeepInDock,
    RemoveFromDock,
    Quit,
    ForceQuit,
    DockSettings,
    OpenTrash,
    EmptyTrash,
};

// What the item would do with a drag of `count` files, as far as that can be told before the
// drop: DragMove for the Trash, DragCopy for an app that opens documents, 0 for none.
uint32_t DockDropAction(const DockItem& item, Wire::ClipboardKind kind, uint32_t count);

struct DockMenuItem
{
    DockMenuKind kind = DockMenuKind::Separator;
    std::string label;
    bool enabled = true;
    std::string reason; // why it is disabled
    uint32_t window = 0;
};

// What the dock does. The shell implements it with ShellAct, the launcher and its settings; a
// test records the calls.
class DockActions
{
public:
    virtual ~DockActions() = default;
    virtual void Launch(std::string_view id) = 0;
    virtual void Activate(uint32_t window) = 0;
    virtual void Minimize(uint32_t window) = 0;
    virtual void OpenWindow(uint32_t app) = 0;
    virtual void Quit(uint32_t app) = 0;
    virtual void ForceQuit(uint32_t app) = 0;
    virtual void HideApp(uint32_t app) = 0;
    virtual void PinsChanged(const std::vector<std::string>& pinned) = 0;
    virtual void Notify(const std::string& text) = 0;
    virtual void OpenTrash() = 0;
    virtual void EmptyTrash() = 0;

protected:
    DockActions() = default;
    DockActions(const DockActions&) = default;
    DockActions& operator=(const DockActions&) = default;
};

struct DockRect
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
};

struct DockSlot
{
    size_t item = 0;
    DockRect rect; // inside the box, from its top left corner
};

struct DockLayout
{
    int32_t width = 0;
    int32_t height = 0;
    std::vector<DockSlot> slots; // the items that fit, in order
    size_t left_out = 0;         // items (not separators) that did not fit
};

struct DockIconRect
{
    uint32_t app = 0;
    DockRect rect; // on the screen
};

// The dock at the bottom, or at a side (M42 1.7, A3a): the items, what a click does and the menu.
// Without a view; the view draws Layout() and sends what it hears to Click, Menu and Choose.
class DockModel final
{
public:
    // At most MaxPinned valid, distinct ids, in order.
    void SetPinned(const std::vector<std::string>& ids);
    const std::vector<std::string>& Pinned() const;

    // The box's thickness is size + 12; `available` is its longest side. Clamped to 32..64.
    // `size` is design pixels; `available` and the layout are device pixels at `scale`.
    void SetGeometry(int32_t size, int32_t available, int32_t scale = 1000);
    // Left and right lay the items out down a column; `available` is then the column's length.
    void SetPosition(DockPosition position);
    DockPosition Position() const;
    int32_t Size() const;
    int32_t Scale() const;

    // `with_trash` adds the fixed Trash item at the end.
    void SetTrash(bool with_trash);
    // Whether the trash holds an entry (its icon); the shell reads it (M42 1.13) and calls Update.
    void SetTrashFull(bool full);
    bool TrashFull() const;

    // Rebuilds the items; the shell calls it after every change of the mirror, of the pinned list
    // (PinsChanged) and about once a second while an item is starting.
    void Update(const ShellMirror& mirror, const Session::Registry& registry, int64_t now_ms);
    // The shell asked `desktop` to start `id`: the item counts as starting until its app connects.
    void NoteLaunch(std::string_view id, int64_t now_ms);

    const std::vector<DockItem>& Items() const;
    const DockLayout& Layout() const;
    bool Shown(size_t item) const;
    // The item under a point inside the box, or NoItem.
    size_t ItemAt(int32_t x, int32_t y) const;
    // The box on a screen of this size, from the screen's top left corner.
    DockRect BoxOn(int32_t output_width, int32_t output_height) const;
    // The flight's targets (32 at most, in item order) on a screen of this size.
    std::vector<DockIconRect> IconRects(int32_t output_width, int32_t output_height) const;

    // M42 1.7's table. A separator or a missing item does nothing.
    void Click(size_t item, DockActions& actions) const;
    std::vector<DockMenuItem> Menu(size_t item) const;
    // A disabled, separator or out of range row does nothing.
    void Choose(size_t item, size_t row, DockActions& actions);

    // Super+Q and Super+H (D20): the focused app, when the shell lists it.
    // Customize mode (M42b): the pinned item `item` is taken out of the dock, or put before the
    // first other pinned item whose middle is past `along` (the layout's x, or y in a column).
    // False for an item that is not pinned.
    bool Unpin(size_t item, DockActions& actions);
    bool MovePin(size_t item, int32_t along, DockActions& actions);
    // The apps the registry lists that are not pinned, for the edit bar; and the pin of one.
    std::vector<std::string> Unpinned(const Session::Registry& registry) const;
    bool Pin(std::string_view id, DockActions& actions);

    void QuitFocused(DockActions& actions) const;
    void HideFocused(DockActions& actions) const;

    // Super+F3: false when no item is shown. Arrows move over the shown items without wrapping,
    // Enter clicks, Shift+F10 gives the menu, Esc leaves.
    bool FocusDock();
    void LeaveDock();
    bool KeyboardFocused() const;
    size_t KeyboardItem() const;
    void Move(int delta);
    void Enter(DockActions& actions) const;
    std::vector<DockMenuItem> KeyboardMenu() const;

private:
    void Fit();
    const DockWindow* Topmost(const DockItem& item) const;
    void OpenOrNotify(const DockItem& item, DockActions& actions) const;

    std::vector<std::string> m_pinned;
    int32_t m_size = DockSizeDefault;
    int32_t m_fit_size = DockSizeDefault; // m_size, less when the box would not fit
    int32_t m_scale = 1000;
    DockPosition m_position = DockPosition::Bottom;
    int32_t m_available = 0x7FFFFFFF;
    bool m_with_trash = false;
    bool m_trash_full = false;
    bool m_files_installed = false;

    std::vector<DockItem> m_items;
    std::vector<bool> m_shown;
    DockLayout m_layout;
    std::vector<std::pair<std::string, int64_t>> m_launches;

    uint32_t m_workspace = 1;
    uint32_t m_focused_app = 0;

    bool m_keyboard = false;
    size_t m_key_item = NoItem;
};

} // namespace FeatherOS::Desktop::Shell

#endif
