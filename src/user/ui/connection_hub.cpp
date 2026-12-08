#include "connection_hub.h"

#include "window_host.h"

#include <algorithm>
#include <limits>

namespace FeatherOS::UI
{

void AppHandler::OnQuitRequested() {}
void AppHandler::OnOpenWindow() {}
void AppHandler::OnMenuChosen(uint32_t, uint32_t) {}
void AppHandler::OnNotifyActivated(uint32_t) {}
void AppHandler::OnClipboardData(const Desktop::Wire::ClipboardSet&) {}
void AppHandler::OnSettingChanged(const Desktop::Wire::SettingValue&) {}

ConnectionHub::ConnectionHub(Desktop::Connection& connection) : m_connection(connection)
{
    m_connection.SetListener(this);
}

ConnectionHub::~ConnectionHub()
{
    m_connection.SetListener(nullptr);
    if (m_handler != nullptr)
    {
        m_connection.SetShellListener(nullptr);
    }
}

void ConnectionHub::SetAppHandler(AppHandler* handler)
{
    m_handler = handler;
    m_connection.SetShellListener(handler);
}

void ConnectionHub::Wake()
{
    m_wake = true;
}

bool ConnectionHub::Ended() const
{
    return m_ended;
}

Desktop::Connection& ConnectionHub::GetConnection()
{
    return m_connection;
}

uint64_t ConnectionHub::NowMs()
{
    return static_cast<uint64_t>(std::max<int64_t>(m_connection.NowMilliseconds(), 0));
}

uint64_t ConnectionHub::NextOrder()
{
    return ++m_order;
}

void ConnectionHub::Register(WindowHost* host)
{
    m_hosts.push_back(host);
}

void ConnectionHub::Unregister(WindowHost* host)
{
    std::erase(m_hosts, host);
}

WindowHost* ConnectionHub::OwnerOf(const Desktop::Window* window) const
{
    if (window == nullptr)
    {
        return nullptr;
    }
    for (WindowHost* host : m_hosts)
    {
        if (host->Owns(window))
        {
            return host;
        }
    }
    return nullptr;
}

bool ConnectionHub::Wait(uint64_t deadline_ms, WindowHost** host, HostEvent* event)
{
    return WaitFor(deadline_ms, nullptr, host, event);
}

bool ConnectionHub::TakeNext(WindowHost* only, WindowHost** host, HostEvent* event)
{
    for (;;)
    {
        WindowHost* best = nullptr;
        uint64_t best_order = 0;
        for (WindowHost* candidate : m_hosts)
        {
            uint64_t order = 0;
            if ((only == nullptr || only == candidate) && candidate->PendingOrder(&order) &&
                (best == nullptr || order < best_order))
            {
                best = candidate;
                best_order = order;
            }
        }
        if (best == nullptr)
        {
            return false;
        }
        // A pending Configure that changes nothing hands out nothing and clears itself, so the
        // next round does not meet it again.
        if (best->Take(event))
        {
            if (host != nullptr)
            {
                *host = best;
            }
            return true;
        }
    }
}

bool ConnectionHub::WaitFor(uint64_t deadline_ms, WindowHost* only, WindowHost** host,
                            HostEvent* event)
{
    for (;;)
    {
        if (TakeNext(only, host, event))
        {
            return true;
        }
        if (m_wake)
        {
            m_wake = false;
            return false;
        }
        if (m_ended)
        {
            return false;
        }
        const uint64_t now = NowMs();
        uint64_t retry = std::numeric_limits<uint64_t>::max();
        bool progressed = false;
        for (WindowHost* candidate : m_hosts)
        {
            uint64_t at = 0;
            if (!candidate->RetryAt(&at))
            {
                continue;
            }
            if (now >= at)
            {
                candidate->RetryNow();
                progressed = true;
            }
            else
            {
                retry = std::min(retry, at);
            }
        }
        if (progressed)
        {
            continue;
        }
        const bool due = now >= deadline_ms;
        int timeout = 0;
        if (!due)
        {
            const uint64_t wake = std::min(deadline_ms, retry);
            timeout = wake == std::numeric_limits<uint64_t>::max()
                          ? -1
                          : static_cast<int>(std::min<uint64_t>(wake - now, 1000 * 1000));
        }
        if (m_connection.Dispatch(timeout) < 0)
        {
            OnDisconnected(Desktop::DisconnectReason::None, 0, "");
        }
        if (m_connection.WatchReady())
        {
            return TakeNext(only, host, event);
        }
        if (due)
        {
            if (TakeNext(only, host, event))
            {
                return true;
            }
            m_wake = false;
            return false;
        }
    }
}

void ConnectionHub::OnTheme(uint32_t theme, uint32_t accent, uint32_t flags)
{
    for (WindowHost* host : m_hosts)
    {
        host->OnTheme(theme, accent, flags);
    }
}

void ConnectionHub::OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width,
                                uint32_t height, uint32_t state)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnConfigure(window, serial, width, height, state);
    }
}

void ConnectionHub::OnCloseRequest(Desktop::Window* window)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnCloseRequest(window);
    }
}

void ConnectionHub::OnPopupDone(Desktop::Window* popup)
{
    if (WindowHost* host = OwnerOf(popup))
    {
        host->OnPopupDone(popup);
    }
}

void ConnectionHub::OnFrame(Desktop::Window* window, uint32_t time_ms)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnFrame(window, time_ms);
    }
}

void ConnectionHub::OnRelease(Desktop::Window* window)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnRelease(window);
    }
}

void ConnectionHub::OnPointerEnter(Desktop::Window* window, int32_t x, int32_t y)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnPointerEnter(window, x, y);
    }
}

void ConnectionHub::OnPointerLeave(Desktop::Window* window)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnPointerLeave(window);
    }
}

void ConnectionHub::OnPointerMotion(Desktop::Window* window, int32_t x, int32_t y, uint32_t time_ms)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnPointerMotion(window, x, y, time_ms);
    }
}

void ConnectionHub::OnPointerButton(Desktop::Window* window, uint32_t button, bool pressed,
                                    uint32_t time_ms, uint32_t modifiers)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnPointerButton(window, button, pressed, time_ms, modifiers);
    }
}

void ConnectionHub::OnPointerScroll(Desktop::Window* window, int32_t horizontal, int32_t vertical,
                                    uint32_t time_ms)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnPointerScroll(window, horizontal, vertical, time_ms);
    }
}

void ConnectionHub::OnKeyEnter(Desktop::Window* window, uint32_t modifiers)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnKeyEnter(window, modifiers);
    }
}

void ConnectionHub::OnKeyLeave(Desktop::Window* window)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnKeyLeave(window);
    }
}

void ConnectionHub::OnKey(Desktop::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
                          uint32_t time_ms)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnKey(window, code, kind, modifiers, time_ms);
    }
}

void ConnectionHub::OnQuitRequested()
{
    if (m_handler != nullptr)
    {
        m_handler->OnQuitRequested();
    }
}

void ConnectionHub::OnOpenWindow()
{
    if (m_handler != nullptr)
    {
        m_handler->OnOpenWindow();
    }
}

void ConnectionHub::OnMenuChosen(uint32_t serial, uint32_t id)
{
    if (m_handler != nullptr)
    {
        m_handler->OnMenuChosen(serial, id);
    }
}

void ConnectionHub::OnNotifyActivated(uint32_t id)
{
    if (m_handler != nullptr)
    {
        m_handler->OnNotifyActivated(id);
    }
}

void ConnectionHub::OnSettingChanged(const Desktop::Wire::SettingValue& value)
{
    if (m_handler != nullptr)
    {
        m_handler->OnSettingChanged(value);
    }
}

void ConnectionHub::OnClipboardData(const Desktop::Wire::ClipboardSet& chunk)
{
    if (m_handler != nullptr)
    {
        m_handler->OnClipboardData(chunk);
    }
}

void ConnectionHub::OnDisconnected(Desktop::DisconnectReason, uint32_t, const char*)
{
    if (m_ended)
    {
        return;
    }
    m_ended = true;
    for (WindowHost* host : m_hosts)
    {
        host->NoteEnded();
    }
}

} // namespace FeatherOS::UI
