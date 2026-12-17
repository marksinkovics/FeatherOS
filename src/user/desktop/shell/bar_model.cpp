#include "user/desktop/shell/bar_model.h"

#include "user/ui/tokens.h"

#include "user/desktop/shell/feather_model.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/wire/shell_messages.h"

#include <string.h>

#include <algorithm>
#include <string>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint32_t ZoneMax = 1; // Wm::Zone::Max
constexpr uint32_t ZoneTopLeft = 4;

std::string_view Field(const char* text, size_t size)
{
    return {text, strnlen(text, size)};
}

BarRow Row(std::string_view label, std::string_view command, bool enabled = true,
           std::string_view keys = {}, uint32_t argument = 0)
{
    BarRow row;
    row.label = Text::Foreign(label);
    row.keys = Text::Foreign(keys);
    row.enabled = enabled;
    row.command = command;
    row.argument = argument;
    return row;
}

BarRow Off(std::string_view label, std::string_view keys = {})
{
    return Row(label, {}, false, keys);
}

BarRow Separator()
{
    BarRow row;
    row.kind = BarRowKind::Separator;
    return row;
}

BarRow Header(std::string_view label)
{
    BarRow row;
    row.kind = BarRowKind::Header;
    row.label = Text::Foreign(label);
    return row;
}

BarMenu Menu(std::string_view title, std::vector<BarRow> rows)
{
    BarMenu menu;
    menu.title = Text::Foreign(title);
    menu.rows = std::move(rows);
    return menu;
}

// The prototype's windowItems(w); the snap and move rows are M40's.
std::vector<BarRow> WindowRows(const Wire::ShellWindow& window, uint32_t workspace_count)
{
    std::vector<BarRow> rows;
    rows.push_back(Row("Minimize", "window.minimize", true, "Super+M"));
    if (window.zone == ZoneMax)
    {
        rows.push_back(Row("Restore", "window.restore", true, "Super+Up"));
    }
    else
    {
        rows.push_back(Row("Maximize", "window.maximize", true, "Super+Up"));
    }
    rows.push_back(Separator());
    rows.push_back(Header("Snap to"));
    rows.push_back(Row("Left half", "window.snap_left", true, "Super+Left"));
    rows.push_back(Row("Right half", "window.snap_right", true, "Super+Right"));
    static const char* const Corners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
    for (uint32_t corner = 0; corner < 4; ++corner)
    {
        rows.push_back(Row(Corners[corner], BarCommandSnap, true, {}, ZoneTopLeft + corner));
    }
    rows.push_back(Separator());
    rows.push_back(Header("Move to"));
    for (uint32_t number = 1; number <= workspace_count; ++number)
    {
        const std::string digit = std::to_string(number);
        BarRow row = Row("Workspace " + digit, "window.move_to_workspace", true, {}, number);
        row.check = true;
        row.checked = window.workspace == number;
        rows.push_back(std::move(row));
    }
    rows.push_back(Separator());
    rows.push_back(Row("Close", "window.close", true, "Super+W"));
    return rows;
}

// The app's own titles and rows (1.6): menu 0 rows are the titles 1 to 12 in order.
std::vector<BarMenu> AppMenus(const ShellMirror::Menu& list)
{
    std::vector<BarMenu> menus;
    for (const Wire::MenuItem& item : list.items)
    {
        if (item.menu == 0 && menus.size() < Wire::MaxMenus)
        {
            BarMenu menu;
            menu.title = Text::Foreign(Field(item.text, sizeof(item.text)));
            menu.from_app = true;
            menus.push_back(std::move(menu));
        }
    }
    for (const Wire::MenuItem& item : list.items)
    {
        if (item.menu == 0 || item.menu > menus.size())
        {
            continue;
        }
        BarRow row;
        row.kind = item.kind == Wire::MenuKindSeparator ? BarRowKind::Separator
                   : item.kind == Wire::MenuKindHeader  ? BarRowKind::Header
                                                        : BarRowKind::Item;
        const std::string_view text = Field(item.text, sizeof(item.text));
        const size_t tab = text.find('\t');
        row.label = Text::Foreign(text.substr(0, tab));
        if (tab != std::string_view::npos)
        {
            row.keys = Text::Foreign(text.substr(tab + 1));
        }
        row.enabled = (item.flags & Wire::MenuEnabled) != 0 && row.kind == BarRowKind::Item;
        row.check = (item.flags & Wire::MenuCheck) != 0;
        row.checked = (item.flags & Wire::MenuChecked) != 0;
        row.glyph = item.glyph;
        if (row.kind == BarRowKind::Item)
        {
            row.command = BarCommandAppItem;
            row.argument = item.id;
        }
        menus[item.menu - 1].rows.push_back(std::move(row));
    }
    return menus;
}

std::string AppName(const Wire::ShellApp* app, const Session::Registry& registry)
{
    if (app == nullptr)
    {
        return "App";
    }
    const std::string_view id = Field(app->app_id, sizeof(app->app_id));
    if ((app->flags & Wire::ShellAppLaunched) != 0)
    {
        if (const Session::AppEntry* entry = registry.Find(id); entry != nullptr)
        {
            return entry->short_name.empty() ? entry->name : entry->short_name;
        }
    }
    return id.empty() ? std::string("App") : std::string(id);
}

} // namespace

int32_t BarPillsWidth(uint32_t count, int32_t scale)
{
    const int32_t pills = static_cast<int32_t>(std::clamp<uint32_t>(count, 1, BarMaxWorkspaces));
    return pills * UI::ScalePx(BarPillWidth, scale) + (pills - 1) * UI::ScalePx(BarPillGap, scale);
}

BarModel::BarModel()
{
    SetCpu(-1);
    SetBattery({});
    m_app_menu.title = Text::Foreign("Desktop");
    m_status = DefaultBarStatus();
    SetClock(0);
    BuildItems();
}

void BarModel::Update(const ShellMirror& mirror, const Session::Registry& registry)
{
    const Wire::ShellState& state = mirror.state;
    m_feather_menu = BuildFeatherMenu(registry);
    m_workspace_count = std::clamp<uint32_t>(state.workspace_count, 1, BarMaxWorkspaces);
    m_workspace = std::clamp<uint32_t>(state.workspace, 1, m_workspace_count);
    std::fill(std::begin(m_windows), std::end(m_windows), 0);
    for (const auto& [id, window] : mirror.windows)
    {
        if (window.workspace >= 1 && window.workspace <= m_workspace_count)
        {
            ++m_windows[window.workspace - 1];
        }
    }

    const auto focused =
        mirror.has_state ? mirror.windows.find(state.focused_window) : mirror.windows.end();
    m_menus.clear();
    if (focused == mirror.windows.end())
    {
        m_focused_app = 0;
        const bool terminal = registry.Find("terminal") != nullptr;
        const bool settings = registry.Find("settings") != nullptr;
        m_app_menu = Menu("Desktop", {Row("About FeatherOS", "system.about"),
                                      Row("System Settings…", BarCommandOpenSettings, settings)});
        m_menus.push_back(Menu("File", {Off("New Folder"), Row("Open Terminal Here",
                                                               BarCommandOpenTerminal, terminal)}));
        // Desktop icons and customize mode are not built (M42 scope).
        m_menus.push_back(Menu("View", {Off("Show Desktop Icons"), Off("Customize Panels…")}));
        m_menus.push_back(Menu("Window", {Row("Minimize All", "desktop.show")}));
        m_menus.push_back(Menu("Help", {Row("About FeatherOS", "system.about"),
                                        Row("Keyboard Shortcuts", "help.shortcuts")}));
        BuildItems();
        return;
    }

    const Wire::ShellWindow& window = focused->second;
    m_focused_app = window.app;
    const auto app_found = mirror.apps.find(window.app);
    const Wire::ShellApp* app = app_found != mirror.apps.end() ? &app_found->second : nullptr;
    const std::string name = AppName(app, registry);
    std::vector<BarRow> app_rows = {Row("About " + name, BarCommandAppAbout), Separator(),
                                    Row("Hide", BarCommandAppHide, true, "Super+H"),
                                    Row("Minimize", "window.minimize", true, "Super+M"),
                                    Row("Quit " + name, BarCommandAppQuit, true, "Super+Q")};
    if (app != nullptr && (app->flags & Wire::ShellAppUnresponsive) != 0)
    {
        app_rows.push_back(Row("Force Quit " + name, BarCommandAppForceQuit));
    }
    m_app_menu = Menu(name, std::move(app_rows));

    const auto list = mirror.menus.find(window.app);
    std::vector<BarMenu> own;
    if (list != mirror.menus.end())
    {
        own = AppMenus(list->second);
    }
    if (own.empty())
    {
        const bool opens = app != nullptr && (app->flags & Wire::ShellAppOpensWindows) != 0;
        m_menus.push_back(Menu("File", {Row("New Window", BarCommandNewWindow, opens),
                                        Row("Close Window", "window.close", true, "Super+W")}));
        m_menus.push_back(Menu("Edit", {Off("Undo", "Ctrl+Z"), Separator(), Off("Cut", "Ctrl+X"),
                                        Off("Copy", "Ctrl+Shift+C"), Off("Paste", "Ctrl+V")}));
    }
    else
    {
        m_menus = std::move(own);
    }
    m_menus.push_back(Menu("Window", WindowRows(window, m_workspace_count)));
    m_menus.push_back(
        Menu("Help", {Off(name + " Help"), Row("Keyboard Shortcuts", "help.shortcuts")}));
    BuildItems();
}

void BarModel::SetClock(int64_t epoch_seconds)
{
#ifdef FEATHEROS_PROBE
    // A probe image runs what a remote Mac sends as administrator; the bar must always say so.
    m_clock = Text::Foreign("REMOTE PROBE  " + ClockText(epoch_seconds, m_twelve_hour));
#else
    m_clock = Text::Foreign(ClockText(epoch_seconds, m_twelve_hour));
#endif
}

void BarModel::SetTwelveHour(bool twelve_hour)
{
    m_twelve_hour = twelve_hour;
}

void BarModel::SetBatteryPercent(bool shown)
{
    m_battery_percent = shown;
}

bool BarModel::BatteryPercent() const
{
    return m_battery_percent;
}

void BarModel::SetCpu(int percent)
{
    m_cpu = Text::Foreign(CpuText(percent));
}

void BarModel::SetBattery(const BatteryState& state)
{
    m_battery = state;
    m_battery_label = Text::Foreign(BatteryText(state));
}

const BatteryState& BarModel::Battery() const
{
    return m_battery;
}

const Text::Foreign& BarModel::BatteryLabel() const
{
    return m_battery_label;
}

void BarModel::SetNetworkUp(bool up)
{
    m_network_up = up;
}

const Text::Foreign& BarModel::CpuLabel() const
{
    return m_cpu;
}

bool BarModel::NetworkUp() const
{
    return m_network_up;
}

void BarModel::SetSound(const SoundState& state)
{
    m_sound = state;
}

const SoundState& BarModel::Sound() const
{
    return m_sound;
}

void BarModel::BuildItems()
{
    m_items.clear();
    m_items.push_back({BarItemKind::Feather, 0, {}, false});
    m_items.push_back({BarItemKind::AppName, 0, {}, false});
    for (size_t menu = 0; menu < m_menus.size(); ++menu)
    {
        m_items.push_back({BarItemKind::Title, menu, {}, false});
    }
    m_items.push_back({BarItemKind::Overflow, 0, {}, false});
    for (const BarItemKind kind : m_status)
    {
        m_items.push_back({kind, 0, {}, false});
    }
}

void BarModel::Arrange(int32_t width, const BarMeasure& measure, int32_t scale)
{
    const auto px = [scale](int32_t design) { return UI::ScalePx(design, scale); };
    const auto padded = [&px](int32_t content) { return 2 * px(BarItemPadding) + content; };
    const int32_t item_top = px(BarItemTop);
    const int32_t item_height = px(BarItemHeight);
    const int32_t status_gap = px(BarStatusGap);
    const int32_t gap = px(BarGap);
    const Text::Foreign ellipsis("\xE2\x80\xA6");
    const int32_t overflow_width = padded(measure(ellipsis, false));
    // The widths of the items left of the status, and of the row they make.
    int32_t left_width = px(BarPadding) - gap;
    int32_t head_width = px(BarPadding) - gap;
    bool titles = false;
    for (BarItem& item : m_items)
    {
        switch (item.kind)
        {
        case BarItemKind::Feather:
            item.rect.width = 2 * px(BarFeatherPadding) + px(BarFeatherSize);
            head_width += item.rect.width + gap;
            break;
        case BarItemKind::AppName:
            item.rect.width = padded(measure(m_app_menu.title, false));
            head_width += item.rect.width + gap;
            break;
        case BarItemKind::Title:
            item.rect.width = padded(measure(m_menus[item.menu].title, false));
            titles = true;
            break;
        case BarItemKind::Overflow:
            item.rect.width = overflow_width;
            continue;
        case BarItemKind::Quill:
        case BarItemKind::Notifications:
            item.rect.width = padded(px(BarStatusGlyph));
            item.shown = true;
            continue;
        case BarItemKind::Workspaces:
            item.rect.width = padded(BarPillsWidth(m_workspace_count, scale));
            item.shown = true;
            continue;
        case BarItemKind::Cpu:
            // As wide as at 100%, so the items left of it do not move with the number.
            item.rect.width = padded(px(BarStatusGlyph) + px(BarItemSpacing) +
                                     measure(Text::Foreign("100%"), true));
            item.shown = true;
            continue;
        case BarItemKind::Battery:
            // The cue's room is there only while there is a cue; the charge is as wide as at 100%.
            item.rect.width = padded(
                (BatteryCueOf(m_battery) == BatteryCue::None ? 1 : 2) *
                    (px(BarStatusGlyph) + px(BarItemSpacing)) +
                (m_battery_percent ? measure(Text::Foreign("100%"), true) : -px(BarItemSpacing)));
            item.shown = m_battery.present;
            continue;
        case BarItemKind::Network:
        case BarItemKind::Volume:
            item.rect.width = padded(px(BarStatusGlyph));
            item.shown = true;
            continue;
        case BarItemKind::Clock:
            item.rect.width = padded(measure(m_clock, true));
            item.shown = true;
            continue;
        }
        left_width += item.rect.width + gap;
    }
    const int32_t least = std::min(left_width, head_width + (titles ? gap + overflow_width : 0));

    const auto is_status = [](BarItemKind kind) { return kind >= BarItemKind::Quill; };
    const auto status_start = [&]
    {
        int32_t total = -status_gap;
        for (const BarItem& item : m_items)
        {
            if (is_status(item.kind) && item.shown)
            {
                total += item.rect.width + status_gap;
            }
        }
        return std::max(width - px(BarPadding) - std::max(total, 0), 0);
    };
    // Status items that give way to the menus, the first to go first.
    for (const BarItemKind hidden : {BarItemKind::Cpu, BarItemKind::Battery, BarItemKind::Network,
                                     BarItemKind::Volume, BarItemKind::Workspaces})
    {
        if (least <= status_start() - gap)
        {
            break;
        }
        for (BarItem& item : m_items)
        {
            if (item.kind == hidden)
            {
                item.shown = false;
            }
        }
    }

    // The status keeps its place at the right whatever the left needs: no title is drawn over it.
    int32_t x = status_start();
    const int32_t limit = x - gap;
    m_left_out = 0;
    for (BarItem& item : m_items)
    {
        if (!is_status(item.kind))
        {
            continue;
        }
        if (!item.shown)
        {
            item.rect = {0, item_top, 0, item_height};
            // A machine without a battery has no item to leave out.
            m_left_out += item.kind != BarItemKind::Battery || m_battery.present ? 1 : 0;
            continue;
        }
        item.rect = {x, item_top, item.rect.width, item_height};
        x += item.rect.width + status_gap;
    }

    const bool all_fit = left_width <= limit;
    const int32_t item_limit = all_fit || !titles ? limit : limit - gap - overflow_width;
    x = px(BarPadding);
    bool full = false;
    m_overflow_menu = Menu("\xE2\x80\xA6", {});
    for (BarItem& item : m_items)
    {
        if (is_status(item.kind))
        {
            continue;
        }
        if (item.kind == BarItemKind::Overflow)
        {
            item.shown = !m_overflow_menu.rows.empty() && x + overflow_width <= limit;
            item.rect = {item.shown ? x : 0, item_top, item.shown ? overflow_width : 0,
                         item_height};
            continue;
        }
        full = full || x + item.rect.width > item_limit;
        item.shown = !full;
        item.rect = {full ? 0 : x, item_top, full ? 0 : item.rect.width, item_height};
        if (!full)
        {
            x += item.rect.width + gap;
            continue;
        }
        ++m_left_out;
        if (item.kind == BarItemKind::Title)
        {
            const BarMenu& menu = m_menus[item.menu];
            if (!m_overflow_menu.rows.empty())
            {
                m_overflow_menu.rows.push_back(Separator());
            }
            BarRow header = Header({});
            header.label = menu.title;
            m_overflow_menu.rows.push_back(std::move(header));
            m_overflow_menu.rows.insert(m_overflow_menu.rows.end(), menu.rows.begin(),
                                        menu.rows.end());
        }
    }
}

const BarMenu& BarModel::OverflowMenu() const
{
    return m_overflow_menu;
}

void BarModel::SetStatus(const std::vector<BarItemKind>& status)
{
    m_status = status;
    BuildItems();
}

const std::vector<BarItemKind>& BarModel::Status() const
{
    return m_status;
}

std::vector<BarItemKind> BarModel::StatusDropped(BarItemKind kind, int32_t x) const
{
    if (std::find(m_status.begin(), m_status.end(), kind) == m_status.end())
    {
        return m_status;
    }
    std::vector<BarItemKind> result;
    bool placed = false;
    for (const BarItem& item : m_items)
    {
        if (item.kind == kind ||
            std::find(m_status.begin(), m_status.end(), item.kind) == m_status.end())
        {
            continue;
        }
        if (!placed && item.shown && x < item.rect.x + item.rect.width / 2)
        {
            result.push_back(kind);
            placed = true;
        }
        result.push_back(item.kind);
    }
    if (!placed)
    {
        result.push_back(kind);
    }
    return result;
}

const char* BarStatusName(BarItemKind kind)
{
    switch (kind)
    {
    case BarItemKind::Quill:
        return "quill";
    case BarItemKind::Workspaces:
        return "workspaces";
    case BarItemKind::Cpu:
        return "cpu";
    case BarItemKind::Battery:
        return "battery";
    case BarItemKind::Network:
        return "network";
    case BarItemKind::Volume:
        return "volume";
    case BarItemKind::Notifications:
        return "notifications";
    case BarItemKind::Clock:
        return "clock";
    default:
        return "";
    }
}

std::optional<BarItemKind> BarStatusKind(std::string_view name)
{
    for (const BarItemKind kind : AllBarStatus())
    {
        if (name == BarStatusName(kind))
        {
            return kind;
        }
    }
    return std::nullopt;
}

std::vector<BarItemKind> DefaultBarStatus()
{
    return {BarItemKind::Quill,         BarItemKind::Workspaces, BarItemKind::Cpu,
            BarItemKind::Battery,       BarItemKind::Network,    BarItemKind::Volume,
            BarItemKind::Notifications, BarItemKind::Clock};
}

std::vector<BarItemKind> AllBarStatus()
{
    return {BarItemKind::Quill,         BarItemKind::Workspaces, BarItemKind::Cpu,
            BarItemKind::Battery,       BarItemKind::Network,    BarItemKind::Volume,
            BarItemKind::Notifications, BarItemKind::Clock};
}

const std::vector<BarItem>& BarModel::Items() const
{
    return m_items;
}

const std::vector<BarMenu>& BarModel::Menus() const
{
    return m_menus;
}

const BarMenu& BarModel::AppMenu() const
{
    return m_app_menu;
}

const BarMenu& BarModel::FeatherMenu() const
{
    return m_feather_menu;
}

const BarMenu* BarModel::MenuOf(size_t item) const
{
    if (item >= m_items.size())
    {
        return nullptr;
    }
    switch (m_items[item].kind)
    {
    case BarItemKind::Feather:
        return &m_feather_menu;
    case BarItemKind::AppName:
        return &m_app_menu;
    case BarItemKind::Title:
        return &m_menus[m_items[item].menu];
    case BarItemKind::Overflow:
        return &m_overflow_menu;
    default:
        return nullptr;
    }
}

std::vector<size_t> BarModel::MenuItems() const
{
    std::vector<size_t> items;
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        if (m_items[index].shown && MenuOf(index) != nullptr)
        {
            items.push_back(index);
        }
    }
    return items;
}

const Text::Foreign& BarModel::ClockLabel() const
{
    return m_clock;
}

uint32_t BarModel::Workspace() const
{
    return m_workspace;
}

uint32_t BarModel::WorkspaceCount() const
{
    return m_workspace_count;
}

bool BarModel::Occupied(uint32_t workspace) const
{
    return workspace >= 1 && workspace <= m_workspace_count && m_windows[workspace - 1] != 0;
}

BarMenu BarModel::WorkspaceMenu() const
{
    std::vector<BarRow> rows;
    for (uint32_t number = 1; number <= m_workspace_count; ++number)
    {
        const std::string digit = std::to_string(number);
        const uint32_t windows = m_windows[number - 1];
        BarRow row = Row("Workspace " + digit + " · " + std::to_string(windows) +
                             (windows == 1 ? " window" : " windows"),
                         "workspace.go", true, "Ctrl+" + digit, number);
        row.check = true;
        row.checked = number == m_workspace;
        rows.push_back(std::move(row));
    }
    rows.push_back(Separator());
    rows.push_back(Row("Remove Workspace " + std::to_string(m_workspace), "workspace.remove",
                       m_workspace_count > 1, {}, m_workspace));
    rows.push_back(Row("Workspace Settings…", BarCommandWorkspaceSettings, true));
    return Menu("Workspaces", std::move(rows));
}

uint32_t BarModel::FocusedApp() const
{
    return m_focused_app;
}

size_t BarModel::LeftOut() const
{
    return m_left_out;
}

size_t BarModel::ItemAt(int32_t x, int32_t y) const
{
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        const BarRect& rect = m_items[index].rect;
        if (m_items[index].shown && x >= rect.x && y >= rect.y && x < rect.x + rect.width &&
            y < rect.y + rect.height)
        {
            return index;
        }
    }
    return NoBarItem;
}

} // namespace FeatherOS::Desktop::Shell
