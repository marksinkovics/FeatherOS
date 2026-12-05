#include "user/desktop/session/supervisor.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr int64_t NoTime = -1;

void Earliest(int64_t* best, int64_t candidate)
{
    if (candidate >= 0 && (*best < 0 || candidate < *best))
    {
        *best = candidate;
    }
}

} // namespace

Supervisor::Supervisor(Host& host, Config config)
    : m_host(host), m_config(std::move(config)), m_decoder(ControlDirection::ToDesktop)
{
    m_shell.words = m_config.shell;
    m_shell.kind = Kind::Shell;
    m_shell.role = RoleShell;
    m_shell.app_id = "shell";
    m_reader.words = m_config.reader;
    m_reader.kind = Kind::Reader;
    m_reader.role = RoleAssistive;
    m_reader.app_id = "reader";
}

void Supervisor::Start(int64_t now)
{
    m_now = now;
    m_started = now;
    m_next_name = now;
    m_last_step = now;
    m_phase = Phase::Starting;
    if (!StartCompositor(now))
    {
        SpawnFailed(now);
    }
}

bool Supervisor::ChannelUp() const
{
    return !m_channel_dead && m_compositor != 0 &&
           (m_phase == Phase::Starting || m_phase == Phase::Running || m_phase == Phase::Ending);
}

Supervisor::Child* Supervisor::FindChild(uint64_t process)
{
    for (Child& child : m_children)
    {
        if (child.process == process)
        {
            return &child;
        }
    }
    return nullptr;
}

void Supervisor::Forget(uint64_t process)
{
    m_children.erase(std::remove_if(m_children.begin(), m_children.end(),
                                    [process](const Child& child)
                                    { return child.process == process; }),
                     m_children.end());
}

Supervisor::Service* Supervisor::ServiceOf(uint64_t process)
{
    if (process == 0)
    {
        return nullptr;
    }
    if (m_shell.process == process)
    {
        return &m_shell;
    }
    return m_reader.process == process ? &m_reader : nullptr;
}

bool Supervisor::StartCompositor(int64_t now)
{
    SpawnRequest request;
    request.kind = Kind::Compositor;
    request.words = m_config.compositor;
    request.control = true;
    uint64_t process = 0;
    if (!m_host.Spawn(request, &process))
    {
        return false;
    }
    Child child;
    child.process = process;
    child.kind = Kind::Compositor;
    m_children.push_back(child);
    m_compositor = process;
    m_decoder = ControlDecoder(ControlDirection::ToDesktop);
    m_queue.clear();
    m_queued_total = 0;
    m_written_total = 0;
    m_channel_dead = false;
    m_ping_outstanding = false;
    m_next_ping = NoTime;
    m_spawn_failures = 0;
    m_retry_at = NoTime;
    m_ready_by = now + ReadyTimeoutMs;
    m_phase = Phase::Starting;
    return true;
}

bool Supervisor::Enqueue(const uint8_t* bytes, size_t length)
{
    if (!ChannelUp())
    {
        return false;
    }
    if (m_queue.size() + length > MaxControlQueue)
    {
        ChannelLost("the control channel is full", m_now);
        return false;
    }
    m_queue.insert(m_queue.end(), bytes, bytes + length);
    m_queued_total += length;
    return true;
}

void Supervisor::QueueBare(ControlOp op)
{
    uint8_t frame[MaxFrameSize];
    const size_t size = EncodeControlBare(op, frame, sizeof(frame));
    if (size != 0)
    {
        Enqueue(frame, size);
    }
}

void Supervisor::Pump(int64_t now)
{
    m_now = now;
    while (ChannelUp() && !m_queue.empty())
    {
        const int64_t taken = m_host.Write(m_queue.data(), m_queue.size());
        if (taken < 0)
        {
            ChannelLost("the control channel failed", now);
            return;
        }
        if (taken == 0)
        {
            break;
        }
        m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<std::ptrdiff_t>(taken));
        m_written_total += static_cast<uint64_t>(taken);
    }
    ReleaseGates();
}

void Supervisor::ChannelLost(const char* reason, int64_t now)
{
    m_channel_dead = true;
    m_queue.clear();
    CompositorEnded(reason, now);
}

void Supervisor::ReleaseGates()
{
    for (Child& child : m_children)
    {
        if (child.gate_waiting && m_written_total >= child.grant_end)
        {
            m_host.OpenGate(child.process);
            child.gate_waiting = false;
        }
    }
}

bool Supervisor::SpawnGranted(const SpawnRequest& request, Kind kind, const char* app_id,
                              uint32_t roles, uint32_t flags, uint64_t* process)
{
    SpawnRequest gated = request;
    gated.kind = kind;
    gated.gate = true;
    if (!m_host.Spawn(gated, process))
    {
        return false;
    }
    Child child;
    child.process = *process;
    child.kind = kind;
    child.app_id = app_id;
    child.roles = roles;
    child.gate_waiting = true;
    m_children.push_back(child);

    Grant grant = {};
    grant.process_low = static_cast<uint32_t>(*process);
    grant.process_high = static_cast<uint32_t>(*process >> 32);
    grant.roles = roles;
    grant.flags = flags;
    strncpy(grant.app_id, app_id, ControlAppIdLength - 1);
    uint8_t frame[MaxFrameSize];
    const size_t size = EncodeControl(grant, frame, sizeof(frame));
    if (size != 0 && Enqueue(frame, size))
    {
        if (Child* added = FindChild(*process))
        {
            added->granted = true;
            added->grant_end = m_queued_total;
        }
    }
    Pump(m_now);
    return true;
}

bool Supervisor::StartService(Service& service, int64_t now)
{
    SpawnRequest request;
    request.words = service.words;
    uint64_t process = 0;
    service.restart_at = NoTime;
    if (!SpawnGranted(request, service.kind, service.app_id, service.role, 0, &process))
    {
        service.ends.push_back(now);
        PruneEnds(&service.ends, now);
        service.restart_at =
            service.ends.size() > ShellFastRestarts ? now + ShellSlowRestartMs : now + 1000;
        m_host.Log("desktop: cannot start a program of the session");
        return false;
    }
    service.process = process;
    return true;
}

void Supervisor::PruneEnds(std::vector<int64_t>* ends, int64_t now) const
{
    ends->erase(std::remove_if(ends->begin(), ends->end(),
                               [now](int64_t at) { return now - at >= RestartWindowMs; }),
                ends->end());
}

void Supervisor::ServiceTimers(int64_t now)
{
    if (m_phase != Phase::Running)
    {
        return;
    }
    Service* services[] = {&m_shell, &m_reader};
    for (Service* service : services)
    {
        if (!service->words.empty() && service->process == 0 && service->restart_at >= 0 &&
            now >= service->restart_at)
        {
            StartService(*service, now);
        }
    }
}

void Supervisor::Step(int64_t now)
{
    const int64_t gap = now - m_last_step;
    if (gap > LateLoopMs && m_ping_outstanding)
    {
        m_ping_sent_at += gap;
    }
    m_last_step = now;
    m_now = now;
    if (!m_names_bound && m_phase != Phase::Done && now >= m_next_name)
    {
        if (m_host.BindName() == NameStatus::Bound)
        {
            m_names_bound = true;
        }
        else if (now - m_started >= NameRetryMs &&
                 (m_phase == Phase::Starting || m_phase == Phase::Running))
        {
            m_host.Log("desktop: cannot bind the session's name");
            BeginTeardown(1, EndKind::LogOut, now);
        }
        m_next_name = now + NameRetryStepMs;
    }
    uint64_t process = 0;
    uint32_t status = 0;
    while (m_host.Reap(&process, &status))
    {
        OnChildEnded(process, status, now);
    }
    if (ChannelUp())
    {
        ReadChannel(now);
    }
    if (m_phase == Phase::Starting && m_ready_by >= 0 && now >= m_ready_by)
    {
        CompositorEnded("the compositor was not ready in time", now);
    }
    ServiceTimers(now);
    RunPing(now);
    if (m_phase == Phase::Cleaning)
    {
        RunCleaning(now);
    }
    if (m_phase == Phase::TextShell && m_text_exit_at >= 0)
    {
        for (Child& child : m_children)
        {
            if (child.term_sent && !child.kill_sent && now >= m_text_exit_at + EndKillMs)
            {
                child.kill_sent = true;
                m_host.Signal(child.process, true);
            }
        }
    }
    if (m_phase == Phase::Ending)
    {
        RunEnding(now);
    }
    Pump(now);
}

// The heartbeat of the compositor's loop: a channel that takes every write says nothing about a
// compositor that does not run, whatever stopped it.
void Supervisor::RunPing(int64_t now)
{
    if (m_phase != Phase::Running || !ChannelUp())
    {
        return;
    }
    if (m_ping_outstanding)
    {
        if (now - m_ping_sent_at >= PingTimeoutMs)
        {
            ChannelLost("the compositor does not answer", now);
        }
        return;
    }
    if (m_next_ping >= 0 && now >= m_next_ping)
    {
        Ping ping = {};
        ping.serial = ++m_ping_serial;
        uint8_t frame[MaxFrameSize];
        const size_t size = EncodeControl(ping, frame, sizeof(frame));
        if (size != 0 && Enqueue(frame, size))
        {
            m_ping_outstanding = true;
            m_ping_sent_at = now;
        }
    }
}

void Supervisor::ReadChannel(int64_t now)
{
    uint8_t buffer[256];
    for (int round = 0; round < 32 && ChannelUp(); ++round)
    {
        const int64_t count = m_host.Read(buffer, sizeof(buffer));
        if (count < 0)
        {
            ChannelLost("the control channel closed", now);
            return;
        }
        if (count == 0)
        {
            return;
        }
        size_t offset = 0;
        while (offset < static_cast<size_t>(count) && ChannelUp())
        {
            offset += m_decoder.Feed(buffer + offset, static_cast<size_t>(count) - offset);
            for (;;)
            {
                ControlMessage message;
                const Wire::DecodeStatus decoded = m_decoder.Next(&message);
                if (decoded == Wire::DecodeStatus::Need)
                {
                    break;
                }
                if (decoded == Wire::DecodeStatus::Bad)
                {
                    ChannelLost("a bad message on the control channel", now);
                    return;
                }
                OnMessage(message, now);
                if (!ChannelUp())
                {
                    return;
                }
            }
        }
    }
}

void Supervisor::OnMessage(const ControlMessage& message, int64_t now)
{
    switch (message.op)
    {
    case ControlOp::Ready:
        if (m_phase != Phase::Starting)
        {
            break;
        }
        m_phase = Phase::Running;
        m_ready_by = NoTime;
        m_next_ping = now + PingIntervalMs;
        m_shell.restart_at = m_shell.words.empty() ? NoTime : now;
        m_reader.restart_at = m_reader.words.empty() ? NoTime : now;
        ServiceTimers(now);
        if (m_first_ready)
        {
            m_first_ready = false;
            for (const LaunchPlan& plan : m_config.start)
            {
                Launch(plan, true, now);
            }
        }
        break;
    case ControlOp::Stuck:
    {
        const uint64_t process =
            ProcessOf(message.body.stuck.process_low, message.body.stuck.process_high);
        Child* child = FindChild(process);
        // Every program that holds a role is one the desktop cannot do without, and one the
        // user cannot Force Quit (I5): the shell, a reader, a settings app.
        if (child != nullptr && child->granted && child->roles != 0 && m_config.watchdog &&
            !child->kill_sent)
        {
            child->kill_sent = true;
            m_host.Signal(process, true);
        }
        break;
    }
    case ControlOp::Pong:
        if (m_ping_outstanding && message.body.pong.serial == m_ping_serial)
        {
            m_ping_outstanding = false;
            m_next_ping = now + PingIntervalMs;
        }
        break;
    case ControlOp::ExitAsked:
        if (m_phase == Phase::Running)
        {
            BeginTeardown(0, EndKind::LogOut, now);
        }
        break;
    default:
        break;
    }
}

void Supervisor::OnChildEnded(uint64_t process, uint32_t status, int64_t now)
{
    Child* found = FindChild(process);
    if (found == nullptr)
    {
        return;
    }
    const Child child = *found;
    Forget(process);
    if (child.gate_waiting)
    {
        m_host.OpenGate(process);
    }
    if (child.kind == Kind::Compositor)
    {
        m_compositor = 0;
        if (m_phase == Phase::Starting || m_phase == Phase::Running)
        {
            CompositorEnded("the compositor ended", now);
        }
        return;
    }
    if (child.kind == Kind::TextShell)
    {
        Finish(1);
        return;
    }
    Service* service = ServiceOf(process);
    if (service != nullptr)
    {
        service->process = 0;
    }
    if (child.granted && (m_phase == Phase::Starting || m_phase == Phase::Running) && ChannelUp())
    {
        if (child.kind == Kind::App && status != 0)
        {
            AppEnded ended = {};
            ended.process_low = static_cast<uint32_t>(process);
            ended.process_high = static_cast<uint32_t>(process >> 32);
            ended.status = status > 255 ? 255 : status;
            uint8_t frame[MaxFrameSize];
            const size_t size = EncodeControl(ended, frame, sizeof(frame));
            if (size != 0)
            {
                Enqueue(frame, size);
            }
        }
        Revoke revoke = {};
        revoke.process_low = static_cast<uint32_t>(process);
        revoke.process_high = static_cast<uint32_t>(process >> 32);
        uint8_t frame[MaxFrameSize];
        const size_t size = EncodeControl(revoke, frame, sizeof(frame));
        if (size != 0)
        {
            Enqueue(frame, size);
        }
    }
    if (service != nullptr && m_phase == Phase::Running)
    {
        service->ends.push_back(now);
        PruneEnds(&service->ends, now);
        service->restart_at =
            service->ends.size() > ShellFastRestarts ? now + ShellSlowRestartMs : now;
    }
}

void Supervisor::CompositorEnded(const char* reason, int64_t now)
{
    if (m_phase != Phase::Starting && m_phase != Phase::Running)
    {
        return;
    }
    char line[160];
    snprintf(line, sizeof(line), "desktop: %s", reason);
    m_host.Log(line);
    m_compositor_ends.push_back(now);
    PruneEnds(&m_compositor_ends, now);
    m_phase = Phase::Cleaning;
    m_clean_at = now;
    m_channel_dead = true;
    m_queue.clear();
    m_shell.restart_at = NoTime;
    m_reader.restart_at = NoTime;
    for (Child& child : m_children)
    {
        if (child.gate_waiting)
        {
            m_host.OpenGate(child.process);
            child.gate_waiting = false;
        }
        child.granted = false;
        if (child.kind == Kind::Compositor && !child.term_sent)
        {
            child.term_sent = true;
            m_host.Signal(child.process, false);
        }
    }
    RunCleaning(now);
}

void Supervisor::RunCleaning(int64_t now)
{
    for (Child& child : m_children)
    {
        const int64_t term_at =
            child.kind == Kind::Compositor ? m_clean_at : m_clean_at + TermAfterMs;
        const int64_t kill_at =
            child.kind == Kind::Compositor ? m_clean_at + TermAfterMs : m_clean_at + KillAfterMs;
        if (!child.term_sent && now >= term_at)
        {
            child.term_sent = true;
            m_host.Signal(child.process, false);
        }
        if (!child.kill_sent && now >= kill_at)
        {
            child.kill_sent = true;
            m_host.Signal(child.process, true);
        }
    }
    if (!m_children.empty() || m_phase != Phase::Cleaning)
    {
        return;
    }
    m_compositor = 0;
    if (m_compositor_ends.size() > CompositorEndsAllowed)
    {
        StartTextShell(now);
        return;
    }
    if (m_retry_at >= 0 && now < m_retry_at)
    {
        return;
    }
    if (!StartCompositor(now))
    {
        SpawnFailed(now);
    }
}

// A compositor that cannot be started is tried again after a pause that doubles, and is not an
// end of one: a shortage that passes (descriptors, memory, socket buffers) must not cost the
// desktop its place. The text shell comes only when it stays.
void Supervisor::SpawnFailed(int64_t now)
{
    ++m_spawn_failures;
    m_host.Log("desktop: cannot start the compositor");
    m_compositor = 0;
    m_channel_dead = true;
    m_queue.clear();
    m_shell.restart_at = NoTime;
    m_reader.restart_at = NoTime;
    if (m_spawn_failures > SpawnFailuresAllowed)
    {
        StartTextShell(now);
        return;
    }
    int64_t pause = SpawnRetryMs;
    for (size_t failure = 1; failure < m_spawn_failures && pause < SpawnRetryMaxMs; ++failure)
    {
        pause *= 2;
    }
    m_retry_at = now + std::min(pause, SpawnRetryMaxMs);
    m_phase = Phase::Cleaning;
    m_clean_at = now;
}

void Supervisor::StartTextShell(int64_t now)
{
    (void)now;
    m_host.Log("desktop: the compositor ended three times in a minute; running a text shell");
    m_phase = Phase::TextShell;
    SpawnRequest request;
    request.kind = Kind::TextShell;
    request.words = m_config.text_shell;
    uint64_t process = 0;
    if (request.words.empty() || !m_host.Spawn(request, &process))
    {
        Finish(1);
        return;
    }
    Child child;
    child.process = process;
    child.kind = Kind::TextShell;
    m_children.push_back(child);
}

void Supervisor::BeginTeardown(int exit_code, EndKind kind, int64_t now)
{
    m_phase = Phase::Ending;
    m_end_at = now;
    m_end_code = exit_code;
    m_end_kind = kind;
    m_quit_sent = false;
    m_shell.restart_at = NoTime;
    m_reader.restart_at = NoTime;
    QueueBare(ControlOp::EndClients);
    Pump(now);
    if (m_phase == Phase::Ending)
    {
        RunEnding(now);
    }
}

void Supervisor::RunEnding(int64_t now)
{
    const bool only_compositor =
        m_children.size() == 1 && m_children.front().kind == Kind::Compositor;
    if (only_compositor && !m_quit_sent && ChannelUp())
    {
        m_quit_sent = true;
        QueueBare(ControlOp::Quit);
        Pump(now);
    }
    for (Child& child : m_children)
    {
        if (!child.term_sent && now >= m_end_at + EndGraceMs)
        {
            child.term_sent = true;
            m_host.Signal(child.process, false);
        }
        if (!child.kill_sent && now >= m_end_at + EndGraceMs + EndKillMs)
        {
            child.kill_sent = true;
            m_host.Signal(child.process, true);
        }
    }
    if (!m_children.empty())
    {
        return;
    }
    m_compositor = 0;
    if (m_end_kind == EndKind::LogOut)
    {
        Finish(m_end_code);
        return;
    }
    if (m_host.Power(m_end_kind == EndKind::Restart))
    {
        Finish(0);
        return;
    }
    m_host.Log("desktop: the kernel refused to end the machine; starting again");
    m_phase = Phase::Starting;
    if (!StartCompositor(now))
    {
        SpawnFailed(now);
    }
}

void Supervisor::Finish(int code)
{
    m_phase = Phase::Done;
    m_finished = true;
    m_finish_code = code;
}

bool Supervisor::Finished(int64_t now, int* code) const
{
    if (!m_finished || now < m_started + MinimumLifeMs)
    {
        return false;
    }
    *code = m_finish_code;
    return true;
}

bool Supervisor::WantsWrite() const
{
    return ChannelUp() && !m_queue.empty();
}

int64_t Supervisor::NextDeadline() const
{
    int64_t best = NoTime;
    if (!m_names_bound && m_phase != Phase::Done)
    {
        Earliest(&best, m_next_name);
    }
    if (m_phase == Phase::Starting)
    {
        Earliest(&best, m_ready_by);
    }
    if (m_phase == Phase::Running)
    {
        Earliest(&best, m_ping_outstanding ? m_ping_sent_at + PingTimeoutMs : m_next_ping);
        Earliest(&best,
                 m_shell.words.empty() || m_shell.process != 0 ? NoTime : m_shell.restart_at);
        Earliest(&best,
                 m_reader.words.empty() || m_reader.process != 0 ? NoTime : m_reader.restart_at);
    }
    if (m_phase == Phase::TextShell && m_text_exit_at >= 0)
    {
        for (const Child& child : m_children)
        {
            if (child.term_sent && !child.kill_sent)
            {
                Earliest(&best, m_text_exit_at + EndKillMs);
            }
        }
    }
    if (m_phase == Phase::Cleaning)
    {
        if (m_children.empty())
        {
            Earliest(&best, m_retry_at);
        }
        for (const Child& child : m_children)
        {
            const bool compositor = child.kind == Kind::Compositor;
            if (!child.term_sent)
            {
                Earliest(&best, compositor ? m_clean_at : m_clean_at + TermAfterMs);
            }
            if (!child.kill_sent)
            {
                Earliest(&best, compositor ? m_clean_at + TermAfterMs : m_clean_at + KillAfterMs);
            }
        }
    }
    if (m_phase == Phase::Ending)
    {
        for (const Child& child : m_children)
        {
            if (!child.term_sent)
            {
                Earliest(&best, m_end_at + EndGraceMs);
            }
            if (!child.kill_sent)
            {
                Earliest(&best, m_end_at + EndGraceMs + EndKillMs);
            }
        }
    }
    if (m_finished)
    {
        Earliest(&best, m_started + MinimumLifeMs);
    }
    return best;
}

uint64_t Supervisor::RunningApp(const char* app_id) const
{
    for (const Child& child : m_children)
    {
        if (child.kind == Kind::App && child.app_id == app_id)
        {
            return child.process;
        }
    }
    return 0;
}

uint32_t Supervisor::RolesOf(uint64_t process) const
{
    for (const Child& child : m_children)
    {
        if (child.process == process)
        {
            return child.roles;
        }
    }
    return 0;
}

size_t Supervisor::LaunchLoad() const
{
    size_t apps = 0;
    for (const Child& child : m_children)
    {
        apps += child.kind == Kind::App ? 1 : 0;
    }
    return apps + 1 + (m_shell.words.empty() ? 0 : 1) + (m_reader.words.empty() ? 0 : 1);
}

Started Supervisor::Launch(const LaunchPlan& plan, bool by_user, int64_t now)
{
    m_now = now;
    Started result;
    if (m_phase != Phase::Running || !ChannelUp())
    {
        result.status = static_cast<uint32_t>(LaunchStatus::CannotStart);
        return result;
    }
    if (LaunchLoad() >= MaxChildren)
    {
        result.status = static_cast<uint32_t>(LaunchStatus::TooManyPrograms);
        return result;
    }
    SpawnRequest request;
    request.detached = true;
    for (size_t index = 0; index < plan.WordCount(); ++index)
    {
        request.words.emplace_back(plan.Word(index));
    }
    uint64_t process = 0;
    if (!SpawnGranted(request, Kind::App, plan.AppId(), plan.Roles(), by_user ? GrantByUser : 0,
                      &process))
    {
        result.status = static_cast<uint32_t>(LaunchStatus::CannotStart);
        return result;
    }
    result.process = process;
    return result;
}

EndResult Supervisor::EndSession(EndKind kind, int64_t now)
{
    m_now = now;
    if (m_phase != Phase::Running)
    {
        return EndResult::Busy;
    }
    if (kind != EndKind::LogOut && !m_host.IsSessionLeader())
    {
        return EndResult::NotLeader;
    }
    BeginTeardown(0, kind, now);
    return EndResult::Started;
}

void Supervisor::RequestExit(int64_t now)
{
    m_now = now;
    switch (m_phase)
    {
    case Phase::Starting:
    case Phase::Running:
    case Phase::Cleaning:
        BeginTeardown(0, EndKind::LogOut, now);
        break;
    case Phase::TextShell:
        for (Child& child : m_children)
        {
            if (!child.term_sent)
            {
                child.term_sent = true;
                m_text_exit_at = now;
                m_host.Signal(child.process, false);
            }
        }
        break;
    default:
        break;
    }
}

bool Supervisor::AcceptsLaunch() const
{
    return m_phase == Phase::Running && ChannelUp();
}

bool Supervisor::CompositorRunning() const
{
    return m_phase == Phase::Running;
}

bool Supervisor::ChannelOpen() const
{
    return ChannelUp();
}

bool Supervisor::InTextShell() const
{
    return m_phase == Phase::TextShell;
}

size_t Supervisor::ChildCount() const
{
    return m_children.size();
}

} // namespace FeatherOS::Desktop::Session
