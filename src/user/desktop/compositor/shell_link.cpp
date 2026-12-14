#include "user/desktop/compositor/shell_link.h"

#include "user/desktop/wire/encoder.h"

#include <string.h>

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

template <typename Body> bool Same(const Body& first, const Body& second)
{
    return memcmp(&first, &second, sizeof(Body)) == 0;
}

} // namespace

ShellLink::ShellLink(Server* server, Desk* desk) : m_server(server), m_desk(desk), m_tasks(server)
{
}

const TasksLink& ShellLink::Tasks() const
{
    return m_tasks;
}

void ShellLink::Reset(ClientId shell)
{
    m_shell = shell;
    m_hints.clear();
    m_cursor = {0, 0};
    m_pending = false;
    m_state_dirty = shell != 0;
    m_menu = MenuSend();
    m_menu_begun = INT64_MIN / 4;
    m_menu_due = -1;
    m_menu_busy = false;
    m_menu_begins = 0;
    // A shell that attaches is told everything again; what it was never told is not told as gone.
    for (auto at = m_windows.begin(); at != m_windows.end();)
    {
        if (!at->second.present)
        {
            at = m_windows.erase(at);
            continue;
        }
        at->second.sent = false;
        at->second.dirty = shell != 0;
        ++at;
    }
    for (auto at = m_apps.begin(); at != m_apps.end();)
    {
        if (!at->second.present)
        {
            at = m_apps.erase(at);
            continue;
        }
        at->second.sent = false;
        at->second.dirty = shell != 0;
        ++at;
    }
}

void ShellLink::Flush(int64_t now)
{
    m_tasks.Flush();
    const ClientId shell = m_server->ShellClient();
    if (shell != m_shell)
    {
        Reset(shell);
    }
    if (m_shell == 0)
    {
        return;
    }
    m_now = now;
    Collect(now);
    Send();
}

void ShellLink::Collect(int64_t now)
{
    CollectApps(now);
    CollectWindows();
    CollectState();
}

void ShellLink::CollectApps(int64_t now)
{
    m_server->AppsOf(&m_infos);
    std::vector<uint32_t> seen;
    seen.reserve(m_infos.size());
    for (const Server::AppInfo& info : m_infos)
    {
        seen.push_back(info.client);
        AppRecord& record = m_apps[info.client];
        Wire::ShellApp body = {};
        body.process_low = static_cast<uint32_t>(info.process);
        body.process_high = static_cast<uint32_t>(info.process >> 32);
        body.flags = info.flags;
        body.windows = info.windows;
        Wire::CopyString(body.app_id, Wire::AppIdLength, info.app_id);
        if (!record.present || !Same(body, record.wanted))
        {
            record.wanted = body;
            record.dirty = true;
        }
        record.present = true;
        record.departed = false;
        record.process = info.process;
    }
    std::sort(seen.begin(), seen.end());
    for (auto at = m_apps.begin(); at != m_apps.end();)
    {
        AppRecord& record = at->second;
        if (!record.present || std::binary_search(seen.begin(), seen.end(), at->first))
        {
            ++at;
            continue;
        }
        if (!record.departed)
        {
            record.departed = true;
            record.departed_at = now;
        }
        const bool held = record.process != 0 && m_server->Granted(record.process) &&
                          now - record.departed_at < DepartedHoldMs;
        if (held)
        {
            if (record.wanted.windows != 0)
            {
                record.wanted.windows = 0;
                record.dirty = true;
            }
            ++at;
            continue;
        }
        // Never sent: no ShellAppGone is owed, and a record kept for a full queue would grow
        // without bound under churn (I10).
        if (!record.sent)
        {
            at = m_apps.erase(at);
            continue;
        }
        record.present = false;
        record.dirty = true;
        ++at;
    }
}

void ShellLink::CollectWindows()
{
    m_desk->GetManager().Infos(&m_window_infos);
    std::vector<uint32_t> seen;
    seen.reserve(m_window_infos.size());
    uint32_t order = 0;
    for (const Wm::WindowInfo& info : m_window_infos)
    {
        const ClientId app = m_server->ClientOf(info.id);
        if (app == 0)
        {
            continue;
        }
        seen.push_back(info.id);
        Wire::ShellWindow body = {};
        body.app = app;
        body.flags = (info.focused ? Wire::ShellWindowFocused : 0) |
                     (info.minimized ? Wire::ShellWindowMinimized : 0) |
                     (info.visible ? Wire::ShellWindowVisible : 0);
        body.workspace = info.workspace;
        body.zone = static_cast<uint32_t>(info.zone);
        body.x = info.frame.x;
        body.y = info.frame.y;
        body.width = info.frame.width;
        body.height = info.frame.height;
        body.order = order++;
        Wire::CopyString(body.title, Wire::TitleLength, m_server->TitleOf(info.id));
        WindowRecord& record = m_windows[info.id];
        if (!record.present || !Same(body, record.wanted))
        {
            record.wanted = body;
            record.dirty = true;
        }
        record.present = true;
    }
    std::sort(seen.begin(), seen.end());
    for (auto at = m_windows.begin(); at != m_windows.end();)
    {
        if (at->second.present && !std::binary_search(seen.begin(), seen.end(), at->first))
        {
            if (!at->second.sent)
            {
                at = m_windows.erase(at);
                continue;
            }
            at->second.present = false;
            at->second.dirty = true;
        }
        ++at;
    }
}

void ShellLink::CollectState()
{
    const Wm::Manager& manager = m_desk->GetManager();
    Wire::ShellState body = {};
    body.output_width = static_cast<uint32_t>(manager.GetOutput().width);
    body.output_height = static_cast<uint32_t>(manager.GetOutput().height);
    body.area_x = manager.GetArea().x;
    body.area_y = manager.GetArea().y;
    body.area_width = manager.GetArea().width;
    body.area_height = manager.GetArea().height;
    body.workspace = manager.Workspace();
    body.workspace_count = manager.WorkspaceCount();
    body.focused_window = manager.Focused();
    body.focused_app = m_server->ClientOf(manager.Focused());
    body.flags = (m_desk->ViewOpen() ? Wire::ShellViewOpen : 0) |
                 (m_server->Closed() ? Wire::ShellLocked : 0) |
                 (m_server->ReaderAttached() ? Wire::ShellReaderAttached : 0);
    if (!Same(body, m_state))
    {
        m_state = body;
        m_state_dirty = true;
    }
}

bool ShellLink::Room() const
{
    return m_server->QueuedBytes(m_shell) < QueueLimit;
}

bool ShellLink::Put(Wire::Opcode opcode, uint32_t object, const uint8_t* message, size_t size)
{
    // A message that cannot be encoded is dropped rather than tried for ever.
    return size == 0 || m_server->SendEvent(m_shell, opcode, object, message, size);
}

bool ShellLink::SendState()
{
    uint8_t message[Wire::MaxMessageSize];
    return Put(Wire::Opcode::ShellState, 0, message,
               Wire::Encode(0, m_state, message, sizeof(message)));
}

bool ShellLink::SendApp(uint32_t id, AppRecord* record)
{
    uint8_t message[Wire::MaxMessageSize];
    if (!record->present)
    {
        return Put(Wire::Opcode::ShellAppGone, id, message,
                   Wire::EncodeBare(Wire::Opcode::ShellAppGone, id, message, sizeof(message)));
    }
    return Put(Wire::Opcode::ShellApp, id, message,
               Wire::Encode(id, record->wanted, message, sizeof(message)));
}

bool ShellLink::SendWindow(uint32_t id, WindowRecord* record)
{
    uint8_t message[Wire::MaxMessageSize];
    if (!record->present)
    {
        return Put(Wire::Opcode::ShellWindowGone, id, message,
                   Wire::EncodeBare(Wire::Opcode::ShellWindowGone, id, message, sizeof(message)));
    }
    return Put(Wire::Opcode::ShellWindow, id, message,
               Wire::Encode(id, record->wanted, message, sizeof(message)));
}

bool ShellLink::SendHint(const Hint& hint)
{
    uint8_t message[Wire::MaxMessageSize];
    Wire::ShellHint body = {};
    body.kind = hint.kind;
    body.value = hint.value;
    return Put(Wire::Opcode::ShellHint, 0, message,
               Wire::Encode(0, body, message, sizeof(message)));
}

void ShellLink::WorkOf(std::vector<Key>* work) const
{
    work->clear();
    if (m_state_dirty)
    {
        work->push_back({KindState, 0});
    }
    for (const auto& entry : m_apps)
    {
        if (entry.second.dirty)
        {
            work->push_back({KindApp, entry.first});
        }
    }
    for (const auto& entry : m_windows)
    {
        if (entry.second.dirty)
        {
            work->push_back({KindWindow, entry.first});
        }
    }
}

// Hints go first: ShellHint 3 must reach the shell before the ShellAppGone it is about. Then every
// dirty object, starting after the one the last round ended with, so that a queue that is full
// again and again cannot keep the later ones from ever being sent.
void ShellLink::Send()
{
    while (!m_hints.empty() && Room())
    {
        SendHint(m_hints.front());
        m_hints.pop_front();
    }
    std::vector<Key> work;
    WorkOf(&work);
    size_t start = 0;
    while (start < work.size() &&
           (work[start].kind < m_cursor.kind ||
            (work[start].kind == m_cursor.kind && work[start].id <= m_cursor.id)))
    {
        ++start;
    }
    if (start == work.size())
    {
        start = 0;
    }
    for (size_t step = 0; step < work.size(); ++step)
    {
        if (!Room())
        {
            break;
        }
        const Key key = work[(start + step) % work.size()];
        if (key.kind == KindState)
        {
            SendState();
            m_state_dirty = false;
        }
        else if (key.kind == KindApp)
        {
            AppRecord& record = m_apps[key.id];
            if (record.sent || record.present)
            {
                SendApp(key.id, &record);
            }
            record.dirty = false;
            record.sent = record.present;
            if (!record.present)
            {
                m_apps.erase(key.id);
            }
        }
        else
        {
            WindowRecord& record = m_windows[key.id];
            if (record.sent || record.present)
            {
                SendWindow(key.id, &record);
            }
            record.dirty = false;
            record.sent = record.present;
            if (!record.present)
            {
                m_windows.erase(key.id);
            }
        }
        m_cursor = key;
    }
    SendNotices();
    SendSettings();
    SendMenus();
    WorkOf(&work);
    m_pending = !work.empty() || !m_hints.empty() || m_menu_busy || m_server->NoticeCount() != 0 ||
                m_server->SettingsUnsent() != 0;
}

// After the lists, so that the shell has been told of the app a notice is from when the queue had
// room for both. The server's ring is bounded (1.9), so a shell that reads slowly misses the
// oldest and is never sent more than the queue takes.
void ShellLink::SendNotices()
{
    uint8_t message[Wire::MaxMessageSize];
    while (Room())
    {
        const Server::Notice* notice = m_server->NoticeFront();
        if (notice == nullptr)
        {
            break;
        }
        Put(Wire::Opcode::Notification, notice->app, message,
            Wire::EncodeRelayed(notice->app, notice->body, message, sizeof(message)));
        m_server->PopNotice();
    }
}

// The asks of the Settings clients, which the server keeps pending until the shell answers or 2 s
// pass; one that finds no room waits for the next round.
void ShellLink::SendSettings()
{
    uint8_t message[Wire::MaxMessageSize];
    while (Room())
    {
        const SettingsRelay::Ask* ask = m_server->SettingUnsent();
        if (ask == nullptr)
        {
            break;
        }
        Put(Wire::Opcode::AppSetting, ask->app, message,
            Wire::EncodeRelayed(ask->app, ask->body, message, sizeof(message)));
        m_server->MarkSettingSent();
    }
}

void ShellLink::SendMenus()
{
    m_menu_due = -1;
    m_menu_busy = false;
    const ClientId app = m_state.focused_app;
    const auto record = m_apps.find(app);
    Server::MenuInfo info = {};
    // The shell is told of the app before its menus, and only the focused app's list is sent (I12).
    if (app == 0 || record == m_apps.end() || !record->second.sent || !record->second.present ||
        !m_server->MenuOf(app, &info))
    {
        return;
    }
    const bool current = m_menu.phase != MenuSend::Phase::None && m_menu.app == app &&
                         m_menu.generation == info.generation;
    if (!current)
    {
        if (m_now - m_menu_begun < MenuIntervalMs)
        {
            m_menu_due = m_menu_begun + MenuIntervalMs;
            return;
        }
        if (!Room())
        {
            m_menu_busy = true;
            return;
        }
        uint8_t message[Wire::MaxMessageSize];
        const Wire::MenuBegin begin = {info.serial, info.count};
        Put(Wire::Opcode::AppMenuBegin, app, message,
            Wire::EncodeRelayed(app, begin, message, sizeof(message)));
        m_menu = MenuSend();
        m_menu.phase = MenuSend::Phase::Items;
        m_menu.app = app;
        m_menu.generation = info.generation;
        m_menu.serial = info.serial;
        m_menu.count = info.count;
        m_menu.states_seen = info.states;
        m_menu.flags.assign(info.count, 0);
        m_menu_begun = m_now;
        ++m_menu_begins;
    }
    if (m_menu.phase == MenuSend::Phase::Items)
    {
        m_menu_busy = !SendMenuItems();
    }
    if (m_menu.phase == MenuSend::Phase::Done && m_menu.states_seen != info.states)
    {
        m_menu_busy = !SendMenuStates(info);
    }
}

bool ShellLink::SendMenuItems()
{
    uint8_t message[Wire::MaxMessageSize];
    while (m_menu.next < m_menu.count && Room())
    {
        const Wire::MenuItem* item = m_server->MenuItemOf(m_menu.app, m_menu.next);
        if (item == nullptr)
        {
            break;
        }
        Put(Wire::Opcode::AppMenuItem, m_menu.app, message,
            Wire::EncodeRelayed(m_menu.app, *item, message, sizeof(message)));
        m_menu.flags[m_menu.next++] = item->flags;
    }
    if (m_menu.next < m_menu.count || !Room())
    {
        return false;
    }
    const Wire::MenuEnd end = {m_menu.serial};
    Put(Wire::Opcode::AppMenuEnd, m_menu.app, message,
        Wire::EncodeRelayed(m_menu.app, end, message, sizeof(message)));
    m_menu.phase = MenuSend::Phase::Done;
    return true;
}

bool ShellLink::SendMenuStates(const Server::MenuInfo& info)
{
    uint8_t message[Wire::MaxMessageSize];
    for (uint32_t index = 0; index < m_menu.count; ++index)
    {
        const Wire::MenuItem* item = m_server->MenuItemOf(m_menu.app, index);
        if (item == nullptr || item->flags == m_menu.flags[index])
        {
            continue;
        }
        if (!Room())
        {
            return false;
        }
        const Wire::MenuState state = {m_menu.serial, item->id, item->flags};
        Put(Wire::Opcode::AppMenuState, m_menu.app, message,
            Wire::EncodeRelayed(m_menu.app, state, message, sizeof(message)));
        m_menu.flags[index] = item->flags;
    }
    m_menu.states_seen = info.states;
    return true;
}

void ShellLink::AppEnded(uint64_t process, uint32_t status)
{
    if (m_server->TakeForceQuit(process) || m_shell == 0 || process == 0)
    {
        return;
    }
    for (const auto& entry : m_apps)
    {
        if (entry.second.present && entry.second.sent && entry.second.process == process)
        {
            if (m_hints.size() >= MaxHints)
            {
                m_hints.pop_front();
            }
            if (status != 0)
            {
                m_hints.push_back({Wire::HintAppStatus, status});
            }
            m_hints.push_back({Wire::HintAppEndedBadly, entry.first});
            m_pending = true;
        }
    }
}

void ShellLink::QuitRefused(uint64_t process)
{
    if (m_shell == 0 || process == 0)
    {
        return;
    }
    for (const auto& entry : m_apps)
    {
        if (entry.second.present && entry.second.sent && entry.second.process == process)
        {
            if (m_hints.size() >= MaxHints)
            {
                m_hints.pop_front();
            }
            m_hints.push_back({Wire::HintQuitRefused, entry.first});
            m_pending = true;
            return;
        }
    }
}

bool ShellLink::Waiting() const
{
    return m_tasks.Waiting() || (m_shell != 0 && m_pending && Room());
}

int64_t ShellLink::NextDeadline() const
{
    // Flush does not look at the records while no shell is attached, so a deadline in the past
    // would keep the loop awake until one is.
    if (m_shell == 0)
    {
        return -1;
    }
    int64_t next = m_menu_due;
    for (const auto& entry : m_apps)
    {
        if (entry.second.present && entry.second.departed)
        {
            const int64_t due = entry.second.departed_at + DepartedHoldMs;
            next = next < 0 || due < next ? due : next;
        }
    }
    return next;
}

size_t ShellLink::DirtyCount() const
{
    std::vector<Key> work;
    WorkOf(&work);
    return work.size();
}

size_t ShellLink::KnownWindows() const
{
    size_t count = 0;
    for (const auto& entry : m_windows)
    {
        count += entry.second.sent && entry.second.present ? 1 : 0;
    }
    return count;
}

size_t ShellLink::Records() const
{
    return m_windows.size() + m_apps.size();
}

uint64_t ShellLink::MenuBegins() const
{
    return m_menu_begins;
}

size_t ShellLink::KnownApps() const
{
    size_t count = 0;
    for (const auto& entry : m_apps)
    {
        count += entry.second.sent && entry.second.present ? 1 : 0;
    }
    return count;
}

} // namespace FeatherOS::Desktop
