#include "connection_hub.h"

#include "window_access.h"
#ifndef FEATHEROS_DOCUMENT_HOST_USER
#include "portal_client.h"
#endif
#include "window_host.h"

#include <algorithm>
#include <limits>

namespace FeatherOS::UI
{

void AppHandler::OnReconnected() {}
void AppHandler::OnQuitRequested() {}
void AppHandler::OnOpenWindow() {}
void AppHandler::OnOpenDocument(const Desktop::Wire::OpenDocument& /*document*/) {}
void AppHandler::OnMenuChosen(uint32_t, uint32_t) {}
void AppHandler::OnNotifyActivated(uint32_t) {}
void AppHandler::OnClipboardData(const Desktop::Wire::ClipboardSet&) {}
void AppHandler::OnSettingChanged(const Desktop::Wire::SettingValue&) {}
void AppHandler::OnModes(const Desktop::Wire::Modes&) {}
void AppHandler::OnModeResult(const Desktop::Wire::ModeResult&) {}

PeerClock::PeerClock(Desktop::Connection& connection) : m_connection(connection) {}

uint64_t PeerClock::NowMs()
{
    return static_cast<uint64_t>(std::max<int64_t>(m_connection.NowMilliseconds(), 0));
}

CompositorClock::CompositorClock(Desktop::Connection& connection) : m_connection(connection) {}

uint64_t CompositorClock::NowMs()
{
    return static_cast<uint64_t>(std::max<int64_t>(m_connection.CompositorNow(), 0));
}

ConnectionHub::ConnectionHub(Desktop::Connection& connection, Clock* clock)
    : m_connection(connection), m_peer_clock(connection), m_compositor_clock(connection),
      m_clock(clock)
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

void ConnectionHub::SetAccessProvider(Desktop::AccessProvider* provider)
{
    m_provider = provider;
    if (m_provider != nullptr)
    {
        m_provider->SetFlags(m_access_flags);
    }
}

uint32_t ConnectionHub::AccessFlags() const
{
    return m_access_flags;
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

// Chosen at each call, not at construction: Time arrives before Welcome, after the hub exists.
Clock& ConnectionHub::Active()
{
    if (m_clock != nullptr)
    {
        return *m_clock;
    }
    return CompositorTimed() ? static_cast<Clock&>(m_compositor_clock) : m_peer_clock;
}

bool ConnectionHub::CompositorTimed()
{
#if FEATHEROS_TEST_BUILD
    return m_clock == nullptr && m_connection.CompositorTimed();
#else
    return false;
#endif
}

uint64_t ConnectionHub::NowMs()
{
    return Active().NowMs();
}

void ConnectionHub::SetClock(Clock* clock)
{
    m_clock = clock;
}

Clock& ConnectionHub::GetClock()
{
    return Active();
}

void ConnectionHub::SetWake(uint64_t deadline_ms)
{
    m_wake_at = deadline_ms;
}

void ConnectionHub::AnnounceWait(uint64_t wake)
{
    const uint32_t received = m_connection.Received();
    const uint32_t queued = m_connection.RequestsQueued();
    if (m_wait_sent && received == m_wait_received && queued == m_wait_queued &&
        wake == m_wait_wake)
    {
        return;
    }
    if (m_connection.SendWait(wake))
    {
        m_wait_sent = true;
        m_wait_received = received;
        m_wait_queued = m_connection.RequestsQueued();
        m_wait_wake = wake;
    }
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
    m_drag_source = m_drag_source == host ? nullptr : m_drag_source;
    m_drop_host = m_drop_host == host ? nullptr : m_drop_host;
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
        RunQueuedActions();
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
        const bool compositor_time = CompositorTimed();
        if (!due)
        {
            uint64_t wake = std::min(deadline_ms, retry);
            if (compositor_time)
            {
                if (m_wake_at > now)
                {
                    wake = std::min(wake, m_wake_at);
                }
                // The compositor sends Time at the wake, so no real-time timeout is wanted.
                timeout = -1;
                AnnounceWait(wake == std::numeric_limits<uint64_t>::max()
                                 ? Desktop::Connection::NoWake
                                 : wake);
            }
            else
            {
                timeout = wake == std::numeric_limits<uint64_t>::max()
                              ? -1
                              : static_cast<int>(std::min<uint64_t>(wake - now, 1000 * 1000));
            }
        }
        const uint32_t received = m_connection.Received();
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
            // A polling program that read nothing new is quiet until its next deadline, and says
            // so; what it read (a Time above all) is first to be run, which its next step does.
            if (compositor_time && m_wake_at > now && m_connection.Received() == received)
            {
                const uint64_t wake = std::min(m_wake_at, retry);
                AnnounceWait(wake == std::numeric_limits<uint64_t>::max()
                                 ? Desktop::Connection::NoWake
                                 : wake);
            }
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

void ConnectionHub::OnReconnected()
{
    // The new compositor says again what a reader wants.
    m_access_flags = 0;
    m_wait_sent = false;
    // The old compositor took its drag with it.
    if (m_drag_source != nullptr)
    {
        m_drag_source->QueueDragEnd(0);
        m_drag_source = nullptr;
    }
    if (m_drop_host != nullptr)
    {
        m_drop_host->QueueDrop(m_drag_over, {0, 0}, 0, nullptr);
        m_drop_host = nullptr;
    }
    if (m_handler != nullptr)
    {
        m_handler->OnReconnected();
    }
}

bool ConnectionHub::StartDrag(WindowHost& host, const DragData& data)
{
    constexpr uint32_t ButtonLeftCode = 0x110;
    if (m_drag_source != nullptr)
    {
        return false;
    }
    if (++m_drag_id == 0)
    {
        ++m_drag_id;
    }
    if (!m_connection.DragStart(m_drag_id, static_cast<uint32_t>(data.kind), data.actions,
                                ButtonLeftCode, data.bytes))
    {
        return false;
    }
    m_drag_source = &host;
    return true;
}

void ConnectionHub::OnDragEnter(Desktop::Window* window, const Desktop::Wire::DragEnter& body)
{
    if (body.kind > static_cast<uint32_t>(Desktop::Wire::ClipboardKind::Files))
    {
        return;
    }
    m_drag_over = {body.drag, static_cast<Desktop::Wire::ClipboardKind>(body.kind), body.actions,
                   body.count, 0};
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnDragOver(window, m_drag_over, {body.x, body.y});
    }
}

void ConnectionHub::OnDragMotion(Desktop::Window* window, const Desktop::Wire::DragMotion& body)
{
    if (body.drag != m_drag_over.drag)
    {
        return;
    }
    m_drag_over.modifiers = static_cast<uint8_t>(body.modifiers);
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnDragOver(window, m_drag_over, {body.x, body.y});
    }
}

void ConnectionHub::OnDragLeave(Desktop::Window* window)
{
    if (WindowHost* host = OwnerOf(window))
    {
        host->OnDragLeave(window);
    }
}

void ConnectionHub::OnDragDrop(Desktop::Window* window, const Desktop::Wire::DragDrop& body)
{
    m_drop_content.Reset();
    m_drop_host = body.drag == m_drag_over.drag ? OwnerOf(window) : nullptr;
    m_drop = body;
    if ((body.flags & Desktop::Wire::DragGrantDrop) == 0 || m_drop_host == nullptr)
    {
        return;
    }
    // No content follows: the portal has the file, if `desktop` let it (G1).
    std::shared_ptr<DropData> drop;
    int descriptor = -1;
    std::string granted_name;
#ifndef FEATHEROS_DOCUMENT_HOST_USER
    if (body.kind == static_cast<uint32_t>(Desktop::Wire::ClipboardKind::Files))
    {
        descriptor = TakeDroppedFile(body.drag, &granted_name);
    }
#endif
    if (descriptor >= 0)
    {
        drop = std::make_shared<DropData>();
        drop->kind = Desktop::Wire::ClipboardKind::Files;
        drop->granted = std::make_shared<const DroppedFile>(descriptor, granted_name);
    }
    DragInfo info = m_drag_over;
    info.modifiers = static_cast<uint8_t>(body.modifiers);
    m_drop_host->QueueDrop(info, {body.x, body.y}, body.action, std::move(drop));
    m_drop_host = nullptr;
}

void ConnectionHub::OnDragData(const Desktop::Wire::ClipboardSet& chunk)
{
    using Desktop::Wire::ClipboardAssembly;
    if (m_drop_host == nullptr || chunk.serial != m_drop.drag)
    {
        return;
    }
    const ClipboardAssembly::Result result =
        m_drop_content.Add(chunk, static_cast<int64_t>(NowMs()));
    if (result == ClipboardAssembly::Result::Pending)
    {
        return;
    }
    // The other program's bytes are checked again here; a bad set delivers nothing.
    std::shared_ptr<DropData> drop;
    if (result == ClipboardAssembly::Result::Complete)
    {
        drop = std::make_shared<DropData>();
        drop->kind = m_drop_content.Kind();
        drop->restricted = (m_drop.flags & Desktop::Wire::DragSourceRestricted) != 0;
        const std::string bytes = m_drop_content.Take();
        if (drop->kind != Desktop::Wire::ClipboardKind::Files)
        {
            drop->text = bytes;
        }
        else if (!DecodeFileList(bytes, &drop->files))
        {
            drop.reset();
        }
    }
    DragInfo info = m_drag_over;
    info.modifiers = static_cast<uint8_t>(m_drop.modifiers);
    m_drop_host->QueueDrop(info, {m_drop.x, m_drop.y}, m_drop.action, std::move(drop));
    m_drop_host = nullptr;
}

void ConnectionHub::OnDragEnd(const Desktop::Wire::DragEnd& body)
{
    if (m_drag_source != nullptr && body.id == m_drag_id)
    {
        m_drag_source->QueueDragEnd(body.action);
        m_drag_source = nullptr;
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

void ConnectionHub::OnOpenDocument(const Desktop::Wire::OpenDocument& document)
{
    if (m_handler != nullptr)
    {
        m_handler->OnOpenDocument(document);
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

void ConnectionHub::OnModes(const Desktop::Wire::Modes& modes)
{
    if (m_handler != nullptr)
    {
        m_handler->OnModes(modes);
    }
}

void ConnectionHub::OnModeResult(const Desktop::Wire::ModeResult& result)
{
    if (m_handler != nullptr)
    {
        m_handler->OnModeResult(result);
    }
}

void ConnectionHub::OnClipboardData(const Desktop::Wire::ClipboardSet& chunk)
{
    if (m_handler != nullptr)
    {
        m_handler->OnClipboardData(chunk);
    }
}

WindowHost* ConnectionHub::HostOfSurface(uint32_t surface) const
{
    for (WindowHost* host : m_hosts)
    {
        if (host->Access() != nullptr && host->OwnsSurface(surface))
        {
            return host;
        }
    }
    return nullptr;
}

void ConnectionHub::OnAccessState(uint32_t flags)
{
    m_access_flags = flags;
    for (WindowHost* host : m_hosts)
    {
        if (host->Access() != nullptr)
        {
            host->Access()->SetFlags(flags);
        }
    }
    if (m_provider != nullptr)
    {
        m_provider->SetFlags(flags);
    }
}

bool ConnectionHub::OnAccessQuery(uint32_t surface, const Desktop::Wire::AccessQuery& query)
{
    const auto now = static_cast<int64_t>(NowMs());
    if (WindowHost* host = HostOfSurface(surface))
    {
        host->Access()->Answer(m_connection, surface, query, now);
        return true;
    }
    if (m_provider != nullptr)
    {
        m_provider->Answer(m_connection, surface, query, now);
        return true;
    }
    return false;
}

bool ConnectionHub::OnAccessAction(uint32_t surface, const Desktop::Wire::AccessAction& action)
{
    const bool provider = HostOfSurface(surface) == nullptr;
    if (provider && m_provider == nullptr)
    {
        return false;
    }
    if (m_actions.size() >= MaxQueuedActions)
    {
        m_connection.SendAccess(
            surface, Desktop::Wire::AccessDone{action.serial, Desktop::Wire::AccessBusy});
        return true;
    }
    m_actions.push_back({surface, action, provider});
    return true;
}

void ConnectionHub::RunQueuedActions()
{
    // A handler may Wait, which comes back here: only the outermost call drains, so one action
    // never runs inside another.
    if (m_running_actions)
    {
        return;
    }
    m_running_actions = true;
    while (!m_actions.empty())
    {
        const QueuedAction queued = m_actions.front();
        m_actions.pop_front();
        // An action may arm a timer that the caller's deadline does not know of: return to it.
        m_wake = true;
        const auto now = static_cast<int64_t>(NowMs());
        if (queued.provider)
        {
            if (m_provider != nullptr)
            {
                m_provider->Perform(m_connection, queued.surface, queued.action, now);
                continue;
            }
        }
        else if (WindowHost* host = HostOfSurface(queued.surface))
        {
            host->Access()->Perform(m_connection, queued.surface, queued.action, now);
            continue;
        }
        m_connection.SendAccess(
            queued.surface,
            Desktop::Wire::AccessDone{queued.action.serial, Desktop::Wire::AccessGone});
    }
    m_running_actions = false;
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
