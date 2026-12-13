#include "user/desktop/shell/dock_model.h"

#include "user/desktop/session/session_wire.h"

#include "user/desktop/wire/glyphs.h"
#include "user/ui/tokens.h"

#include <string.h>

#include <algorithm>
#include <map>

namespace FeatherOS::Desktop::Shell
{

namespace
{

std::string Bounded(const char* text, size_t capacity)
{
    return std::string(text, strnlen(text, capacity));
}

int32_t Clamp(int32_t size)
{
    return std::min(DockSizeMax, std::max(DockSizeMin, size));
}

struct Group
{
    std::string id;
    std::vector<uint32_t> apps;
};

} // namespace

void DockModel::SetPinned(const std::vector<std::string>& ids)
{
    m_pinned.clear();
    for (const std::string& id : ids)
    {
        if (m_pinned.size() >= MaxPinned)
        {
            break;
        }
        if (Session::ValidAppId(id) &&
            std::find(m_pinned.begin(), m_pinned.end(), id) == m_pinned.end())
        {
            m_pinned.push_back(id);
        }
    }
}

const std::vector<std::string>& DockModel::Pinned() const
{
    return m_pinned;
}

void DockModel::SetGeometry(int32_t size, int32_t available, int32_t scale)
{
    m_size = Clamp(size);
    m_available = available;
    m_scale = scale;
    Fit();
}

void DockModel::SetPosition(DockPosition position)
{
    m_position = position;
    Fit();
}

DockPosition DockModel::Position() const
{
    return m_position;
}

int32_t DockModel::Size() const
{
    return m_fit_size;
}

int32_t DockModel::Scale() const
{
    return m_scale;
}

void DockModel::SetTrash(bool with_trash)
{
    m_with_trash = with_trash;
}

void DockModel::SetTrashFull(bool full)
{
    m_trash_full = full;
}

bool DockModel::TrashFull() const
{
    return m_trash_full;
}

void DockModel::NoteLaunch(std::string_view id, int64_t now_ms)
{
    for (auto& launch : m_launches)
    {
        if (launch.first == id)
        {
            launch.second = now_ms;
            return;
        }
    }
    m_launches.emplace_back(std::string(id), now_ms);
}

void DockModel::Update(const ShellMirror& mirror, const Session::Registry& registry, int64_t now_ms)
{
    m_workspace = mirror.has_state ? mirror.state.workspace : 1;
    m_focused_app = mirror.has_state ? mirror.state.focused_app : 0;
    m_files_installed = registry.Find("files") != nullptr;

    std::map<uint32_t, std::vector<DockWindow>> windows;
    for (const auto& entry : mirror.windows)
    {
        DockWindow window;
        window.id = entry.first;
        window.app = entry.second.app;
        window.flags = entry.second.flags;
        window.workspace = entry.second.workspace;
        window.order = entry.second.order;
        window.title = Bounded(entry.second.title, sizeof(entry.second.title));
        windows[window.app].push_back(std::move(window));
    }

    // Launched apps grouped by id in the order of their first connection; the rest, each alone.
    std::vector<Group> launched;
    std::vector<uint32_t> foreign;
    for (const auto& entry : mirror.apps)
    {
        if ((entry.second.flags & Wire::ShellAppLaunched) == 0)
        {
            foreign.push_back(entry.first);
            continue;
        }
        const std::string id = Bounded(entry.second.app_id, sizeof(entry.second.app_id));
        if (Session::ListedOnlyWithWindows(registry, id) && windows.count(entry.first) == 0)
        {
            continue;
        }
        auto group = std::find_if(launched.begin(), launched.end(),
                                  [&](const Group& candidate) { return candidate.id == id; });
        if (group == launched.end())
        {
            launched.push_back({id, {}});
            group = launched.end() - 1;
        }
        group->apps.push_back(entry.first);
    }

    // A launch is forgotten when its app is there or the time ran out.
    m_launches.erase(std::remove_if(m_launches.begin(), m_launches.end(),
                                    [&](const std::pair<std::string, int64_t>& launch)
                                    {
                                        return now_ms - launch.second >= DockStartingMs ||
                                               std::any_of(launched.begin(), launched.end(),
                                                           [&](const Group& group)
                                                           { return group.id == launch.first; });
                                    }),
                     m_launches.end());

    const uint32_t generic_glyph = Wire::GlyphByName("shapes", 6);
    auto make = [&](bool is_launched, const std::string& id, const std::vector<uint32_t>& apps)
    {
        DockItem item;
        item.launched = is_launched;
        item.id = id;
        const Session::AppEntry* entry = is_launched ? registry.Find(id) : nullptr;
        item.registered = entry != nullptr;
        item.name = entry != nullptr ? entry->name : (id.empty() ? std::string("(unnamed)") : id);
        item.glyph = entry != nullptr ? entry->glyph : generic_glyph;
        item.color = entry != nullptr ? entry->color : Session::DefaultColor;
        item.apps = apps;
        item.running = !apps.empty();
        for (uint32_t number : apps)
        {
            const auto app = mirror.apps.find(number);
            if (app != mirror.apps.end())
            {
                if ((app->second.flags & Wire::ShellAppUnresponsive) != 0)
                {
                    item.hung.push_back(number);
                    item.unresponsive = true;
                }
                if (item.open_app == 0 && (app->second.flags & Wire::ShellAppOpensWindows) != 0)
                {
                    item.open_app = number;
                }
            }
            const auto own = windows.find(number);
            if (own != windows.end())
            {
                item.windows.insert(item.windows.end(), own->second.begin(), own->second.end());
            }
        }
        std::sort(item.windows.begin(), item.windows.end(),
                  [](const DockWindow& a, const DockWindow& b) { return a.order < b.order; });
        if (item.running)
        {
            bool all_minimized = !item.windows.empty();
            bool focused = false;
            for (const DockWindow& window : item.windows)
            {
                all_minimized = all_minimized && (window.flags & Wire::ShellWindowMinimized) != 0;
                focused = focused || (window.flags & Wire::ShellWindowFocused) != 0;
            }
            item.dot = all_minimized ? DockDot::Minimized
                                     : (focused ? DockDot::Focused : DockDot::Running);
        }
        else if (is_launched)
        {
            item.starting = std::any_of(m_launches.begin(), m_launches.end(),
                                        [&](const auto& launch) { return launch.first == id; });
        }
        return item;
    };

    std::vector<DockItem> pinned_items;
    for (const std::string& id : m_pinned)
    {
        if (registry.Find(id) == nullptr)
        {
            continue;
        }
        std::vector<uint32_t> apps;
        const auto group = std::find_if(launched.begin(), launched.end(),
                                        [&](const Group& candidate) { return candidate.id == id; });
        if (group != launched.end())
        {
            apps = group->apps;
            launched.erase(group);
        }
        DockItem item = make(true, id, apps);
        item.pinned = true;
        pinned_items.push_back(std::move(item));
    }
    std::vector<DockItem> others;
    others.reserve(launched.size());
    for (const Group& group : launched)
    {
        others.push_back(make(true, group.id, group.apps));
    }
    for (uint32_t number : foreign)
    {
        others.push_back(make(false, Bounded(mirror.apps.at(number).app_id, 64), {number}));
    }

    m_items.clear();
    auto separator = [&]
    {
        DockItem item;
        item.kind = DockKind::Separator;
        m_items.push_back(item);
    };
    for (DockItem& item : pinned_items)
    {
        m_items.push_back(std::move(item));
    }
    if (!others.empty())
    {
        if (!m_items.empty())
        {
            separator();
        }
        for (DockItem& item : others)
        {
            m_items.push_back(std::move(item));
        }
    }
    if (m_with_trash)
    {
        if (!m_items.empty())
        {
            separator();
        }
        DockItem trash;
        trash.kind = DockKind::Trash;
        trash.id = "trash";
        trash.name = "Trash";
        trash.glyph =
            m_trash_full ? Wire::GlyphByName("trashfull", 9) : Wire::GlyphByName("trash", 5);
        trash.color = Session::DefaultColor;
        trash.registered = true;
        m_items.push_back(std::move(trash));
    }
    Fit();
}

void DockModel::Fit()
{
    m_shown.assign(m_items.size(), true);
    const auto px = [this](int32_t design) { return UI::ScalePx(design, m_scale); };
    m_fit_size = m_size;
    int32_t size = px(m_fit_size);
    const int32_t edge = px(DockBorder) + px(DockPadding);
    const int32_t gap = px(DockGap);
    const int32_t separator_width = px(DockSeparatorWidth);
    const int32_t separator_margin = px(DockSeparatorMargin);
    auto advance = [&](size_t index)
    {
        return m_items[index].kind == DockKind::Separator ? separator_width + 2 * separator_margin
                                                          : size;
    };
    auto settle = [&]
    {
        // A separator stays only between two shown items.
        size_t last_item = NoItem;
        for (size_t i = 0; i < m_items.size(); ++i)
        {
            if (m_items[i].kind != DockKind::Separator && m_shown[i])
            {
                last_item = i;
            }
        }
        bool after_item = false;
        for (size_t i = 0; i < m_items.size(); ++i)
        {
            if (m_items[i].kind == DockKind::Separator)
            {
                m_shown[i] = after_item && last_item != NoItem && i < last_item;
                after_item = false;
            }
            else if (m_shown[i])
            {
                after_item = true;
            }
        }
    };
    auto length = [&]
    {
        int32_t total = 2 * edge;
        int32_t count = 0;
        for (size_t i = 0; i < m_items.size(); ++i)
        {
            if (m_shown[i])
            {
                total += advance(i);
                ++count;
            }
        }
        return count > 0 ? total + (count - 1) * gap : total;
    };
    settle();
    while (length() > m_available && m_fit_size > DockSizeMin)
    {
        size = px(--m_fit_size);
    }
    while (length() > m_available)
    {
        size_t victim = NoItem;
        for (size_t i = m_items.size(); i-- > 0 && victim == NoItem;)
        {
            if (m_shown[i] && m_items[i].kind == DockKind::App && !m_items[i].pinned)
            {
                victim = i;
            }
        }
        for (size_t i = m_items.size(); i-- > 0 && victim == NoItem;)
        {
            if (m_shown[i] && m_items[i].kind == DockKind::App)
            {
                victim = i;
            }
        }
        if (victim == NoItem)
        {
            break;
        }
        m_shown[victim] = false;
        settle();
    }

    m_layout = DockLayout();
    const bool vertical = IsVertical(m_position);
    int32_t run = edge;
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        if (m_items[i].kind != DockKind::Separator && !m_shown[i])
        {
            ++m_layout.left_out;
        }
        if (!m_shown[i])
        {
            continue;
        }
        DockSlot slot;
        slot.item = i;
        if (m_items[i].kind == DockKind::Separator)
        {
            slot.rect = vertical ? DockRect{edge + px(4), run + separator_margin, size - 2 * px(4),
                                            separator_width}
                                 : DockRect{run + separator_margin, edge + px(4), separator_width,
                                            size - 2 * px(4)};
        }
        else
        {
            slot.rect =
                vertical ? DockRect{edge, run, size, size} : DockRect{run, edge, size, size};
        }
        m_layout.slots.push_back(slot);
        run += advance(i) + gap;
    }
    m_layout.width = vertical ? size + 2 * edge : length();
    m_layout.height = vertical ? length() : size + 2 * edge;

    if (m_keyboard && (m_key_item >= m_items.size() || !m_shown[m_key_item] ||
                       m_items[m_key_item].kind == DockKind::Separator))
    {
        m_keyboard = false;
        m_key_item = NoItem;
        FocusDock();
    }
}

const std::vector<DockItem>& DockModel::Items() const
{
    return m_items;
}

const DockLayout& DockModel::Layout() const
{
    return m_layout;
}

bool DockModel::Shown(size_t item) const
{
    return item < m_shown.size() && m_shown[item];
}

size_t DockModel::ItemAt(int32_t x, int32_t y) const
{
    for (const DockSlot& slot : m_layout.slots)
    {
        if (m_items[slot.item].kind != DockKind::Separator && x >= slot.rect.x &&
            x < slot.rect.x + slot.rect.width && y >= slot.rect.y &&
            y < slot.rect.y + slot.rect.height)
        {
            return slot.item;
        }
    }
    return NoItem;
}

DockRect DockModel::BoxOn(int32_t output_width, int32_t output_height) const
{
    const int32_t margin = UI::ScalePx(DockMargin, m_scale);
    DockRect box;
    box.width = m_layout.width;
    box.height = m_layout.height;
    switch (m_position)
    {
    case DockPosition::Bottom:
        box.x = (output_width - m_layout.width) / 2;
        box.y = output_height - margin - m_layout.height;
        break;
    case DockPosition::Left:
        box.x = margin;
        box.y = (output_height - m_layout.height) / 2;
        break;
    case DockPosition::Right:
        box.x = output_width - margin - m_layout.width;
        box.y = (output_height - m_layout.height) / 2;
        break;
    }
    return box;
}

std::vector<DockIconRect> DockModel::IconRects(int32_t output_width, int32_t output_height) const
{
    std::vector<DockIconRect> rects;
    const DockRect box = BoxOn(output_width, output_height);
    const int32_t left = box.x;
    const int32_t top = box.y;
    for (const DockSlot& slot : m_layout.slots)
    {
        const DockItem& item = m_items[slot.item];
        if (item.kind != DockKind::App)
        {
            continue;
        }
        for (uint32_t app : item.apps)
        {
            if (rects.size() >= 32)
            {
                return rects;
            }
            rects.push_back(
                {app, {left + slot.rect.x, top + slot.rect.y, slot.rect.width, slot.rect.height}});
        }
    }
    return rects;
}

const DockWindow* DockModel::Topmost(const DockItem& item) const
{
    const DockWindow* here = nullptr;
    for (const DockWindow& window : item.windows)
    {
        if (window.workspace != m_workspace)
        {
            continue;
        }
        if ((window.flags & Wire::ShellWindowMinimized) == 0)
        {
            return &window;
        }
        if (here == nullptr)
        {
            here = &window;
        }
    }
    if (here != nullptr)
    {
        return here;
    }
    return item.windows.empty() ? nullptr : &item.windows.front();
}

void DockModel::OpenOrNotify(const DockItem& item, DockActions& actions) const
{
    if (item.open_app != 0)
    {
        actions.OpenWindow(item.open_app);
    }
    else
    {
        actions.Notify(item.name + " has no window to open");
    }
}

uint32_t DockDropAction(const DockItem& item, Wire::ClipboardKind kind, uint32_t count)
{
    if (kind != Wire::ClipboardKind::Files || count == 0)
    {
        return 0;
    }
    if (item.kind == DockKind::Trash)
    {
        return Wire::DragMove;
    }
    const bool takes = item.kind == DockKind::App && item.launched && item.registered &&
                       (item.id == "notes" || item.id == "viewer");
    return takes && count <= Session::MaxDocuments ? Wire::DragCopy : 0;
}

void DockModel::Click(size_t index, DockActions& actions) const
{
    if (index < m_items.size() && m_items[index].kind == DockKind::Trash)
    {
        if (m_files_installed)
        {
            actions.OpenTrash();
        }
        else
        {
            actions.Notify("Files is not installed");
        }
        return;
    }
    if (index >= m_items.size() || m_items[index].kind != DockKind::App)
    {
        return;
    }
    const DockItem& item = m_items[index];
    if (!item.running)
    {
        if (item.registered && !item.starting)
        {
            actions.Launch(item.id);
        }
        return;
    }
    if (item.windows.empty())
    {
        OpenOrNotify(item, actions);
        return;
    }
    for (const DockWindow& window : item.windows)
    {
        if ((window.flags & Wire::ShellWindowFocused) != 0 && window.workspace == m_workspace &&
            (window.flags & Wire::ShellWindowMinimized) == 0)
        {
            actions.Minimize(window.id);
            return;
        }
    }
    actions.Activate(Topmost(item)->id);
}

std::vector<DockMenuItem> DockModel::Menu(size_t index) const
{
    std::vector<DockMenuItem> rows;
    if (index >= m_items.size() ||
        (m_items[index].kind != DockKind::App && m_items[index].kind != DockKind::Trash))
    {
        return rows;
    }
    const DockItem& item = m_items[index];
    auto add = [&](DockMenuKind kind, std::string label, bool enabled = true,
                   std::string reason = std::string(), uint32_t window = 0)
    {
        DockMenuItem row;
        row.kind = kind;
        row.label = std::move(label);
        row.enabled = enabled;
        row.reason = std::move(reason);
        row.window = window;
        rows.push_back(std::move(row));
    };
    auto rule = [&] { add(DockMenuKind::Separator, std::string()); };

    if (item.kind == DockKind::Trash)
    {
        add(DockMenuKind::OpenTrash, "Open", m_files_installed, "Needs Files");
        add(DockMenuKind::EmptyTrash, "Empty Trash…", m_trash_full, "The Trash is empty");
        return rows;
    }
    if (!item.windows.empty())
    {
        add(DockMenuKind::Show, "Show");
    }
    else
    {
        add(DockMenuKind::Open, "Open", item.running || (item.registered && !item.starting),
            item.starting ? "Starting" : "Not installed");
    }
    if (item.windows.size() >= 2)
    {
        rule();
        for (const DockWindow& window : item.windows)
        {
            add(DockMenuKind::Window, window.title.empty() ? item.name : window.title, true,
                std::string(), window.id);
        }
    }
    if (item.launched && item.registered)
    {
        rule();
        if (item.pinned)
        {
            add(DockMenuKind::RemoveFromDock, "Remove from Dock");
        }
        else
        {
            const bool room = m_pinned.size() < MaxPinned;
            add(DockMenuKind::KeepInDock, "Keep in Dock", room, "The dock keeps 16 items");
        }
    }
    if (item.running)
    {
        rule();
        add(DockMenuKind::Quit, "Quit");
        if (item.unresponsive)
        {
            add(DockMenuKind::ForceQuit, "Force Quit");
        }
    }
    rule();
    add(DockMenuKind::DockSettings, "Dock Settings", false, "Needs Settings");
    return rows;
}

void DockModel::Choose(size_t index, size_t row, DockActions& actions)
{
    const std::vector<DockMenuItem> rows = Menu(index);
    if (row >= rows.size() || !rows[row].enabled)
    {
        return;
    }
    const DockItem& item = m_items[index];
    switch (rows[row].kind)
    {
    case DockMenuKind::Show:
        actions.Activate(Topmost(item)->id);
        break;
    case DockMenuKind::Open:
        if (item.running)
        {
            OpenOrNotify(item, actions);
        }
        else
        {
            actions.Launch(item.id);
        }
        break;
    case DockMenuKind::Window:
        actions.Activate(rows[row].window);
        break;
    case DockMenuKind::KeepInDock:
        m_pinned.push_back(item.id);
        actions.PinsChanged(m_pinned);
        break;
    case DockMenuKind::RemoveFromDock:
        m_pinned.erase(std::remove(m_pinned.begin(), m_pinned.end(), item.id), m_pinned.end());
        actions.PinsChanged(m_pinned);
        break;
    case DockMenuKind::Quit:
        for (uint32_t app : item.apps)
        {
            actions.Quit(app);
        }
        break;
    case DockMenuKind::ForceQuit:
        for (uint32_t app : item.hung)
        {
            actions.ForceQuit(app);
        }
        break;
    case DockMenuKind::OpenTrash:
        actions.OpenTrash();
        break;
    case DockMenuKind::EmptyTrash:
        actions.EmptyTrash();
        break;
    case DockMenuKind::Separator:
    case DockMenuKind::DockSettings:
        break;
    }
}

bool DockModel::Unpin(size_t item, DockActions& actions)
{
    if (item >= m_items.size() || !m_items[item].pinned)
    {
        return false;
    }
    const std::string id = m_items[item].id;
    m_pinned.erase(std::remove(m_pinned.begin(), m_pinned.end(), id), m_pinned.end());
    actions.PinsChanged(m_pinned);
    return true;
}

bool DockModel::MovePin(size_t item, int32_t along, DockActions& actions)
{
    if (item >= m_items.size() || !m_items[item].pinned)
    {
        return false;
    }
    const bool column = IsVertical(m_position);
    const std::string id = m_items[item].id;
    std::vector<std::string> order;
    bool placed = false;
    for (const DockSlot& slot : m_layout.slots)
    {
        const DockItem& other = m_items[slot.item];
        if (!other.pinned || other.id == id)
        {
            continue;
        }
        const int32_t middle =
            column ? slot.rect.y + slot.rect.height / 2 : slot.rect.x + slot.rect.width / 2;
        if (!placed && along < middle)
        {
            order.push_back(id);
            placed = true;
        }
        order.push_back(other.id);
    }
    if (!placed)
    {
        order.push_back(id);
    }
    // Pins the registry does not know are not drawn; they keep their place at the end.
    for (const std::string& pin : m_pinned)
    {
        if (std::find(order.begin(), order.end(), pin) == order.end())
        {
            order.push_back(pin);
        }
    }
    if (order == m_pinned)
    {
        return true;
    }
    m_pinned = std::move(order);
    actions.PinsChanged(m_pinned);
    return true;
}

std::vector<std::string> DockModel::Unpinned(const Session::Registry& registry) const
{
    std::vector<std::string> ids;
    for (const Session::AppEntry& entry : registry.Entries())
    {
        if (std::find(m_pinned.begin(), m_pinned.end(), entry.id) == m_pinned.end())
        {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

bool DockModel::Pin(std::string_view id, DockActions& actions)
{
    if (m_pinned.size() >= MaxPinned ||
        std::find(m_pinned.begin(), m_pinned.end(), id) != m_pinned.end())
    {
        return false;
    }
    m_pinned.emplace_back(id);
    actions.PinsChanged(m_pinned);
    return true;
}

void DockModel::QuitFocused(DockActions& actions) const
{
    if (m_focused_app != 0)
    {
        actions.Quit(m_focused_app);
    }
}

void DockModel::HideFocused(DockActions& actions) const
{
    if (m_focused_app != 0)
    {
        actions.HideApp(m_focused_app);
    }
}

bool DockModel::FocusDock()
{
    size_t first = NoItem;
    size_t focused = NoItem;
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        if (!m_shown[i] || m_items[i].kind == DockKind::Separator)
        {
            continue;
        }
        first = first == NoItem ? i : first;
        if (focused == NoItem && m_items[i].dot == DockDot::Focused)
        {
            focused = i;
        }
    }
    if (first == NoItem)
    {
        return false;
    }
    m_keyboard = true;
    m_key_item = focused != NoItem ? focused : first;
    return true;
}

void DockModel::LeaveDock()
{
    m_keyboard = false;
    m_key_item = NoItem;
}

bool DockModel::KeyboardFocused() const
{
    return m_keyboard;
}

size_t DockModel::KeyboardItem() const
{
    return m_keyboard ? m_key_item : NoItem;
}

void DockModel::Move(int delta)
{
    if (!m_keyboard || delta == 0)
    {
        return;
    }
    const int step = delta > 0 ? 1 : -1;
    for (size_t i = m_key_item;;)
    {
        if ((step < 0 && i == 0) || (step > 0 && i + 1 >= m_items.size()))
        {
            return;
        }
        i += static_cast<size_t>(step);
        if (m_shown[i] && m_items[i].kind != DockKind::Separator)
        {
            m_key_item = i;
            return;
        }
    }
}

void DockModel::Enter(DockActions& actions) const
{
    if (m_keyboard)
    {
        Click(m_key_item, actions);
    }
}

std::vector<DockMenuItem> DockModel::KeyboardMenu() const
{
    return m_keyboard ? Menu(m_key_item) : std::vector<DockMenuItem>();
}

} // namespace FeatherOS::Desktop::Shell
