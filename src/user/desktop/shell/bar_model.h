#ifndef FEATHEROS_USER_DESKTOP_SHELL_BAR_MODEL_H
#define FEATHEROS_USER_DESKTOP_SHELL_BAR_MODEL_H

#include "user/desktop/sound_device.h"
#include "user/desktop/client/shell.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/shell/status.h"
#include "user/text/foreign.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// The prototype's #bar, .bi, #menus, #status and .wsd (M42 1.7).
constexpr int32_t BarPadding = 6;
constexpr int32_t BarGap = 2;
constexpr int32_t BarStatusGap = 1;
constexpr int32_t BarItemSpacing = 5; // between a glyph and its number
// 24 high in the 27 rows above the bottom line; the browser puts the half pixel below.
constexpr int32_t BarItemTop = 2;
constexpr int32_t BarItemHeight = 24;
constexpr int32_t BarItemPadding = 8;
constexpr int32_t BarItemRadius = 4;
constexpr int32_t BarFeatherPadding = 6;
constexpr int32_t BarFeatherSize = 17;
constexpr int32_t BarStatusGlyph = 16;
constexpr int32_t BarPillWidth = 14;
constexpr int32_t BarPillHeight = 10;
constexpr int32_t BarPillGap = 3;
constexpr int32_t BarPillRadius = 2;
constexpr uint32_t BarMaxWorkspaces = 9;

enum class BarItemKind : uint8_t
{
    Feather,
    AppName,
    Title,
    Overflow, // the titles that do not fit
    Quill,
    Workspaces,
    Cpu,
    Network,
    Volume,
    Notifications,
    Clock,
    Battery, // last so that the numbers of the others stay
};

struct BarRect
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
};

enum class BarRowKind : uint8_t
{
    Item,
    Separator,
    Header,
};

// One row of a menu of the bar. Labels and keys are kept as `Foreign` whoever wrote them, so a
// row of an app's list can only be drawn as one (I15).
struct BarRow
{
    BarRowKind kind = BarRowKind::Item;
    Text::Foreign label;
    Text::Foreign keys;
    bool enabled = false;
    bool check = false;
    bool checked = false;
    uint32_t glyph = 0; // a wire glyph number, 0 for none
    // What the row does (D16): an id of shell/commands, or one of the Bar* ids below; empty for a
    // disabled row that names nothing yet.
    std::string_view command;
    uint32_t argument = 0;
    // Why a disabled row is (D18); a menu shows it where the keys are.
    std::string_view reason;
};

// Commands the bar's menus name that Quill does not list. `argument` is the app's row id for
// BarCommandAppItem, a Wm::Zone for BarCommandSnap.
constexpr std::string_view BarCommandAppItem = "app.item";
constexpr std::string_view BarCommandAppAbout = "app.about";
constexpr std::string_view BarCommandAppHide = "app.hide";
constexpr std::string_view BarCommandAppQuit = "app.quit";
constexpr std::string_view BarCommandAppForceQuit = "app.force_quit";
constexpr std::string_view BarCommandNewWindow = "app.new_window";
constexpr std::string_view BarCommandSnap = "window.snap";
constexpr std::string_view BarCommandOpenTerminal = "terminal.open";
constexpr std::string_view BarCommandOpenSettings = "settings.open";
constexpr std::string_view BarCommandWorkspaceSettings = "settings.workspaces";

struct BarMenu
{
    Text::Foreign title;
    bool from_app = false;
    std::vector<BarRow> rows;
};

struct BarItem
{
    BarItemKind kind = BarItemKind::Feather;
    size_t menu = 0; // a Title's index into Menus()
    BarRect rect;
    bool shown = false;
};

// `tabular`: the clock's equal-width digits.
using BarMeasure = std::function<int32_t(const Text::Foreign& text, bool tabular)>;

// M42 1.7. Titles that do not fit go from the right into the "..." menu. A status item is never
// covered; CPU, battery, network, volume and workspaces are hidden, in that order, when even that
// menu does not fit beside the app's name.
class BarModel final
{
public:
    BarModel();

    // Arrange must follow.
    void Update(const ShellMirror& mirror, const Session::Registry& registry);
    void SetClock(int64_t epoch_seconds);
    // Takes effect at the next SetClock.
    void SetTwelveHour(bool twelve_hour);
    // Arrange must follow: the battery item is narrower without the text.
    void SetBatteryPercent(bool shown);
    bool BatteryPercent() const;
    // A negative percent is one not yet known. Arrange need not follow: the item's width is fixed.
    void SetCpu(int percent);
    // The battery item is shown only with a battery present. Arrange must follow a change of
    // `present`.
    void SetBattery(const BatteryState& state);
    void SetNetworkUp(bool up);
    void SetSound(const SoundState& state);
    // `width` and the rectangles are device pixels; `measure` must measure at `scale`.
    void Arrange(int32_t width, const BarMeasure& measure, int32_t scale = 1000);

    const std::vector<BarItem>& Items() const;
    const std::vector<BarMenu>& Menus() const;
    // "Desktop" with no focused window.
    const BarMenu& AppMenu() const;
    // The Feather menu, whatever has the focus.
    const BarMenu& FeatherMenu() const;
    // The left out titles' menus, each under a header with its title.
    const BarMenu& OverflowMenu() const;
    // The menu an item opens: the Feather menu, the app's, a title's, the overflow's; null for
    // the others.
    const BarMenu* MenuOf(size_t item) const;
    // The shown items that open a menu, in order.
    std::vector<size_t> MenuItems() const;
    const Text::Foreign& ClockLabel() const;
    const Text::Foreign& CpuLabel() const;
    const BatteryState& Battery() const;
    const Text::Foreign& BatteryLabel() const;
    bool NetworkUp() const;
    const SoundState& Sound() const;
    uint32_t Workspace() const;
    uint32_t WorkspaceCount() const;
    bool Occupied(uint32_t workspace) const;
    // The workspaces item's right-click list.
    BarMenu WorkspaceMenu() const;
    // 0 with no focused window.
    uint32_t FocusedApp() const;
    // Items of the bar not shown, the unused "..." not counted.
    size_t LeftOut() const;
    // The item at a point of the bar, or NoBarItem.
    size_t ItemAt(int32_t x, int32_t y) const;

    // The status items shown, left to right (`bar.items`); Arrange must follow.
    void SetStatus(const std::vector<BarItemKind>& status);
    const std::vector<BarItemKind>& Status() const;
    // `status` with `kind` taken out and put before the first remaining item whose middle is right
    // of `x` (last when there is none); the bar's own order when `kind` is not shown.
    std::vector<BarItemKind> StatusDropped(BarItemKind kind, int32_t x) const;

private:
    void BuildItems();

    std::vector<BarItem> m_items;
    std::vector<BarItemKind> m_status;
    std::vector<BarMenu> m_menus;
    BarMenu m_app_menu;
    BarMenu m_feather_menu;
    BarMenu m_overflow_menu;
    Text::Foreign m_clock;
    bool m_twelve_hour = false;
    bool m_battery_percent = true;
    Text::Foreign m_cpu;
    BatteryState m_battery;
    Text::Foreign m_battery_label;
    bool m_network_up = false;
    SoundState m_sound;
    uint32_t m_workspace = 1;
    uint32_t m_workspace_count = 1;
    uint32_t m_windows[BarMaxWorkspaces] = {};
    uint32_t m_focused_app = 0;
    size_t m_left_out = 0;
};

// The names `bar.items` lists, and nullopt for a name that is none.
const char* BarStatusName(BarItemKind kind);
std::optional<BarItemKind> BarStatusKind(std::string_view name);
std::vector<BarItemKind> DefaultBarStatus();
// Every item `bar.items` may list, in the order a newly turned on item is placed.
std::vector<BarItemKind> AllBarStatus();

constexpr size_t NoBarItem = static_cast<size_t>(-1);

// The width of the workspaces item's pills for `count` workspaces.
int32_t BarPillsWidth(uint32_t count, int32_t scale = 1000);

} // namespace FeatherOS::Desktop::Shell

#endif
