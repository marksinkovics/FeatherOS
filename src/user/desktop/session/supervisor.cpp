#include "user/desktop/session/supervisor.h"

#include "user/desktop/session/gate.h"
#include "user/desktop/session/session_wire.h"
#include "user/ui/portal_wire.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string_view>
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

std::string_view HomeOf(const SessionIdentity& identity)
{
    return identity.account.home[0] == '/' ? std::string_view(identity.account.home)
                                           : std::string_view("/");
}

} // namespace

Supervisor::Supervisor(Host& host, Config config)
    : m_host(host), m_config(std::move(config)), m_link(host, host),
      m_decoder(ControlDirection::ToDesktop)
{
    m_shell.words = m_config.shell;
    m_shell.kind = Kind::Shell;
    m_shell.role = RoleShell;
    m_shell.app_id = "shell";
    m_reader.words = m_config.reader;
    m_reader.kind = Kind::Reader;
    m_reader.role = RoleAssistive;
    m_reader.app_id = ReaderAppId;
    m_portal.words = m_config.portal;
    m_portal.kind = Kind::Reader;
    m_portal.role = RolePortal;
    m_portal.app_id = PortalAppId;
}

void Supervisor::Start(int64_t now)
{
    m_now = now;
    m_started = now;
    m_next_name = now;
    m_last_step = now;
    m_phase = Phase::Starting;
    Execute(m_machine.Start(m_config.startup), now);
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
    if (m_reader.process == process)
    {
        return &m_reader;
    }
    return m_portal.process == process ? &m_portal : nullptr;
}

bool Supervisor::StartCompositor(int64_t now)
{
    SpawnRequest request;
    request.kind = Kind::Compositor;
    request.words = m_config.compositor;
    request.view = CompositorView(StartsTester(request.words));
    if (m_config.boot_veil && !m_veil_used)
    {
        request.words.emplace_back("--boot-veil");
    }
    request.control = true;
    uint64_t process = 0;
    if (!m_host.Spawn(request, &process))
    {
        return false;
    }
    Child child;
    child.process = process;
    child.kind = Kind::Compositor;
    m_veil_used = true;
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

void Supervisor::SendScreen(const SetSession& screen)
{
    uint8_t frame[MaxFrameSize];
    const size_t size = EncodeControl(screen, frame, sizeof(frame));
    if (size != 0)
    {
        Enqueue(frame, size);
    }
}

// Carries out what the phase machine said, in its order (M43 1.1). A screen is told to the
// compositor only while it runs: a new one is told the machine's current screen at its Ready.
void Supervisor::Execute(const Commands& commands, int64_t now)
{
    bool start_session = false;
    bool no_identity = false;
    for (const Command& command : commands)
    {
        switch (command.kind)
        {
        case CommandKind::DeafConsole:
            if (!m_host.DeafenConsole())
            {
                m_host.Log("desktop: cannot make the console deaf");
            }
            break;
        case CommandKind::SpawnCompositor:
            if (!StartCompositor(now))
            {
                SpawnFailed(now);
            }
            break;
        case CommandKind::Hold:
            if (!m_host.HoldConsoles(command.hold))
            {
                m_host.Log("desktop: cannot change the hold on the consoles");
            }
            break;
        case CommandKind::SetSession:
            if (m_phase == Phase::Running && ChannelUp())
            {
                SendScreen(command.screen);
            }
            break;
        case CommandKind::SpawnGreeter:
            StartGreeter(command.greeter, now);
            break;
        case CommandKind::StartSession:
            if (OpenSession(command.uid))
            {
                start_session = true;
            }
            else
            {
                no_identity = true;
            }
            break;
        case CommandKind::EndClients:
            m_shell.restart_at = NoTime;
            m_reader.restart_at = NoTime;
            m_portal.restart_at = NoTime;
            if (m_phase == Phase::Running && ChannelUp())
            {
                QueueBare(ControlOp::EndClients);
            }
            break;
        case CommandKind::EndCancelled:
        {
            // The reader and the portal may have obeyed the request and ended.
            m_reader.restart_at = m_reader.words.empty() || m_reader.process != 0 ? NoTime : now;
            m_portal.restart_at = m_portal.words.empty() || m_portal.process != 0 ? NoTime : now;
            m_shell.restart_at = m_shell.words.empty() || m_shell.process != 0 ? NoTime : now;
            QuitRefusal refusal = {};
            refusal.process_low = static_cast<uint32_t>(m_refuser);
            refusal.process_high = static_cast<uint32_t>(m_refuser >> 32);
            uint8_t frame[MaxFrameSize];
            const size_t size = EncodeControl(ControlOp::EndCancelled, &refusal, sizeof(refusal),
                                              frame, sizeof(frame));
            if (size != 0 && ChannelUp())
            {
                Enqueue(frame, size);
            }
            break;
        }
        case CommandKind::Sync:
            m_host.Sync();
            break;
        case CommandKind::Power:
            if (m_host.Power(command.power == EndRestart))
            {
                Finish(0);
                return;
            }
            m_host.Log("desktop: the kernel refused to end the machine");
            Execute(m_machine.PowerFailed(), now);
            break;
        case CommandKind::Check:
        {
            m_check_id = command.check;
            CheckResult result;
            if (m_link.BeginCheck(command.uid, now, &result))
            {
                Execute(m_machine.CheckDone(command.check, result.result, result.wait_ms), now);
            }
            break;
        }
        case CommandKind::AbortCheck:
            m_link.AbortCheck();
            break;
        case CommandKind::Verdict:
            m_link.SendVerdict(command.serial, {command.result, command.wait_ms});
            m_link.Flush();
            break;
        case CommandKind::Kill:
            if (command.target == KillTarget::Apps)
            {
                SignalApps(command.force);
            }
            else if (command.target == KillTarget::Shell)
            {
                CloseSession(now);
            }
            else if (command.greeter == m_greeter_number)
            {
                KillGreeter(command.force);
            }
            break;
        case CommandKind::CantLock:
            m_host.Log("desktop: cannot lock: the account has no password to open with");
            break;
        default:
            break;
        }
    }
    if (start_session && m_phase == Phase::Running)
    {
        StartSessionPrograms(now);
    }
    ShowGreeter(now);
    // A session that cannot be given its user is ended before anything of it ran. A `--user` run
    // has no greeter to go back to and stays bare.
    if (no_identity && !m_config.startup.forced)
    {
        Execute(m_machine.EndAsked(EndLogOut, now), now);
    }
}

bool Supervisor::SessionRuns() const
{
    return m_session_wanted && !m_machine.Ending();
}

bool Supervisor::OpenSession(uint32_t uid)
{
    m_session_wanted = false;
    m_session_person = false;
    m_identity = SessionIdentity{};
    if (m_config.startup.forced && uid == m_config.own_user)
    {
        m_session_wanted = true;
        return true;
    }
    if (uid == 0 || !m_host.LoadIdentity(uid, &m_identity) || m_identity.account.uid != uid ||
        m_identity.account.gid == 0)
    {
        m_identity = SessionIdentity{};
        m_host.Log("desktop: cannot read the account of the session; starting nothing");
        return false;
    }
    m_session_wanted = true;
    m_session_person = true;
    return true;
}

// I18: nothing of the session may outlive it. The grants go back before the signals, since the
// compositor has one Shell holder and the next session's shell must get the role.
void Supervisor::CloseSession(int64_t now)
{
    m_session_wanted = false;
    m_session_person = false;
    m_identity = SessionIdentity{};
    m_shell.restart_at = NoTime;
    m_reader.restart_at = NoTime;
    m_portal.restart_at = NoTime;
    m_shell.process = 0;
    m_reader.process = 0;
    m_portal.process = 0;
    for (Child& child : m_children)
    {
        if (child.kind != Kind::Shell && child.kind != Kind::Reader && child.kind != Kind::App)
        {
            continue;
        }
        if (child.gate_waiting)
        {
            m_host.OpenGate(child.process);
            child.gate_waiting = false;
        }
        if (child.granted && ChannelUp())
        {
            Revoke revoke = {};
            revoke.process_low = static_cast<uint32_t>(child.process);
            revoke.process_high = static_cast<uint32_t>(child.process >> 32);
            uint8_t frame[MaxFrameSize];
            const size_t size = EncodeControl(revoke, frame, sizeof(frame));
            if (size != 0)
            {
                Enqueue(frame, size);
            }
        }
        child.granted = false;
        child.roles = 0;
        if (!child.term_sent)
        {
            child.term_sent = true;
            m_host.Signal(child.process, false);
        }
        if (!child.kill_sent)
        {
            child.kill_at = now + EndKillMs;
        }
    }
}

void Supervisor::ApplyIdentity(SpawnRequest* request) const
{
    if (m_session_person)
    {
        request->as_user = true;
        request->identity = m_identity;
        // D10, I17: a session of its own with /dev/null.
        request->detached = true;
    }
}

uint32_t Supervisor::GrantSession() const
{
    return m_machine.SessionNumber() << GrantSessionShift;
}

void Supervisor::SignalApps(bool force)
{
    for (Child& child : m_children)
    {
        if ((child.kind == Kind::App || child.kind == Kind::Reader) && !child.kill_sent)
        {
            child.term_sent = true;
            child.kill_sent = force;
            m_host.Signal(child.process, force);
        }
    }
}

bool Supervisor::HasChild(bool shell_too) const
{
    return std::any_of(m_children.begin(), m_children.end(),
                       [shell_too](const Child& child)
                       {
                           return child.kind == Kind::App || child.kind == Kind::Reader ||
                                  (shell_too && child.kind == Kind::Shell);
                       });
}

void Supervisor::AdvanceEnd(int64_t now)
{
    for (Child& child : m_children)
    {
        if (child.kill_at >= 0 && now >= child.kill_at && !child.kill_sent)
        {
            child.kill_sent = true;
            m_host.Signal(child.process, true);
        }
    }
    if (m_phase != Phase::Starting && m_phase != Phase::Running && m_phase != Phase::Cleaning)
    {
        return;
    }
    if (m_machine.Ending() && !HasChild(false))
    {
        Execute(m_machine.AppsGone(), now);
    }
    if (m_machine.Phase() == SessionPhase::Ending && !HasChild(true))
    {
        Execute(m_machine.SessionGone(), now);
    }
}

void Supervisor::StartSessionPrograms(int64_t now)
{
    if (!SessionRuns())
    {
        return;
    }
    m_shell.restart_at = m_shell.words.empty() ? NoTime : now;
    m_reader.restart_at = m_reader.words.empty() ? NoTime : now;
    m_portal.restart_at = m_portal.words.empty() ? NoTime : now;
    ServiceTimers(now);
    if (!m_apps_started)
    {
        m_apps_started = true;
        for (const LaunchPlan& plan : m_config.start)
        {
            Launch(plan, true, now);
        }
    }
}

void Supervisor::StartGreeter(uint32_t number, int64_t now)
{
    if (m_phase == Phase::Starting || m_phase == Phase::Cleaning)
    {
        m_greeter_deferred = number;
        return;
    }
    uint64_t process = 0;
    SpawnRequest request;
    request.words = m_config.greeter;
    request.view = GreeterView();
    request.detached = true;
    if (m_phase != Phase::Running || !ChannelUp() || m_config.greeter.empty() ||
        !SpawnGranted(request, Kind::Greeter, "greeter", RoleLock, 0, &process))
    {
        m_host.Log("desktop: cannot start the greeter");
        Execute(m_machine.GreeterEnded(number, now), now);
        return;
    }
    m_greeter_process = process;
    m_greeter_number = number;
    m_greeter_shown = 0;
    m_link.Attach();
    ShowGreeter(now);
}

void Supervisor::ShowGreeter(int64_t now)
{
    if (!m_link.Attached())
    {
        return;
    }
    uint32_t mode = GreeterModeLogin;
    switch (m_machine.Phase())
    {
    case SessionPhase::Locked:
        mode = GreeterModeLock;
        break;
    case SessionPhase::Ending:
        mode = GreeterModeEnding;
        break;
    default:
        break;
    }
    if (mode == m_greeter_shown)
    {
        return;
    }
    m_greeter_shown = mode;
    std::vector<uint32_t> persons;
    m_link.Show(mode, mode == GreeterModeEnding ? m_machine.PowerKind() : 0, m_machine.HasSession(),
                m_machine.SessionUser(), now, &persons);
    m_machine.SetPeople(std::move(persons));
    m_link.Flush();
}

// The grant goes back before the signal: the compositor has one Lock holder, and a greeter that
// ignored SIGTERM must not keep the role from the next one.
void Supervisor::KillGreeter(bool force)
{
    if (m_greeter_process == 0)
    {
        return;
    }
    if (Child* child = FindChild(m_greeter_process))
    {
        if (child->granted && ChannelUp())
        {
            Revoke revoke = {};
            revoke.process_low = static_cast<uint32_t>(m_greeter_process);
            revoke.process_high = static_cast<uint32_t>(m_greeter_process >> 32);
            uint8_t frame[MaxFrameSize];
            const size_t size = EncodeControl(revoke, frame, sizeof(frame));
            if (size != 0)
            {
                Enqueue(frame, size);
            }
        }
        child->granted = false;
        child->kill_sent = child->kill_sent || force;
        child->term_sent = true;
    }
    m_host.Signal(m_greeter_process, force);
}

void Supervisor::PumpGreeter(int64_t now)
{
    LinkInput input;
    while (m_link.Attached() && m_link.Next(&input))
    {
        switch (input.event)
        {
        case LinkEvent::Attempt:
            Execute(m_machine.Attempt(m_greeter_number, input.serial, input.uid), now);
            m_link.DropAttempt();
            break;
        case LinkEvent::Violation:
            m_host.Log("desktop: the greeter sent what its channel may not carry");
            Execute(m_machine.GreeterMisbehaved(m_greeter_number), now);
            break;
        case LinkEvent::Power:
            // The kernel lets only a session's leader end the machine: asked before anything of
            // the session is ended for it.
            if (!m_host.IsSessionLeader())
            {
                m_host.Log("desktop: power from the greeter, but desktop leads no session");
            }
            else if (m_phase == Phase::Running)
            {
                Execute(m_machine.PowerAsked(m_greeter_number, input.kind, now), now);
            }
            break;
        default:
            break;
        }
    }
    if (m_link.Attached() && !m_link.Flush())
    {
        Execute(m_machine.GreeterMisbehaved(m_greeter_number), now);
    }
    CheckResult result;
    if (m_link.Checking() && m_link.Step([this] { return m_host.Milliseconds(); }, &result))
    {
        Execute(m_machine.CheckDone(m_check_id, result.result, result.wait_ms), now);
    }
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
                              uint32_t roles, uint32_t flags, uint64_t* process, uint64_t asker)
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
    child.flags = flags;
    m_children.push_back(child);
    SendGrant(m_children.back(), asker);
    Pump(m_now);
    return true;
}

bool Supervisor::SendGrant(Child& child, uint64_t asker)
{
    Grant grant = {};
    grant.process_low = static_cast<uint32_t>(child.process);
    grant.process_high = static_cast<uint32_t>(child.process >> 32);
    grant.roles = child.roles;
    grant.flags = child.flags;
    grant.asker_low = static_cast<uint32_t>(asker);
    grant.asker_high = static_cast<uint32_t>(asker >> 32);
    strncpy(grant.app_id, child.app_id.c_str(), ControlAppIdLength - 1);
    uint8_t frame[MaxFrameSize];
    const size_t size = EncodeControl(grant, frame, sizeof(frame));
    const uint64_t process = child.process;
    if (size == 0 || !Enqueue(frame, size))
    {
        return false;
    }
    // Enqueue may have dropped the channel and with it changed the children.
    if (Child* added = FindChild(process))
    {
        added->granted = true;
        added->grant_end = m_queued_total;
    }
    return true;
}

void Supervisor::RegrantApps()
{
    std::vector<uint64_t> apps;
    for (const Child& child : m_children)
    {
        if (child.kind == Kind::App && !child.term_sent && !child.granted)
        {
            apps.push_back(child.process);
        }
    }
    for (const uint64_t process : apps)
    {
        if (Child* child = FindChild(process); child != nullptr && ChannelUp())
        {
            SendGrant(*child);
        }
    }
    if (!apps.empty())
    {
        Pump(m_now);
    }
}

bool Supervisor::StartService(Service& service, int64_t now)
{
    SpawnRequest request;
    request.words = service.words;
    ApplyIdentity(&request);
    uint64_t process = 0;
    service.restart_at = NoTime;
    if (!SpawnGranted(request, service.kind, service.app_id, service.role, GrantSession(),
                      &process))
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
    if (m_phase != Phase::Running || !SessionRuns())
    {
        return;
    }
    Service* services[] = {&m_shell, &m_reader, &m_portal};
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
    PumpGreeter(now);
    Execute(m_machine.Tick(now), now);
    AdvanceEnd(now);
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
        // The compositor is born closed and is told the screen before anything is granted.
        Execute(m_machine.CompositorRestarted(), now);
        RegrantApps();
        if (m_greeter_deferred != 0)
        {
            const uint32_t number = m_greeter_deferred;
            m_greeter_deferred = 0;
            StartGreeter(number, now);
        }
        if (m_session_wanted)
        {
            StartSessionPrograms(now);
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
    case ControlOp::QuitRefused:
        if (m_phase == Phase::Running)
        {
            m_refuser =
                ProcessOf(message.body.refusal.process_low, message.body.refusal.process_high);
            Execute(m_machine.QuitRefused(), now);
        }
        break;
    case ControlOp::LockAsked:
        if (m_phase == Phase::Running)
        {
            Execute(m_machine.LockAsked(m_config.can_unlock), now);
        }
        break;
    case ControlOp::ExitAsked:
        if (m_phase == Phase::Running)
        {
            BeginTeardown(0, EndKind::LogOut, now);
        }
        break;
    case ControlOp::DropGrant:
        OnDropGrant(message.body.drop);
        break;
    default:
        break;
    }
}

// The compositor is trusted to have seen the user's release; `desktop` adds what only it knows:
// the session is open and unlocked, and the target is an app it started from a confined entry.
void Supervisor::OnDropGrant(const DropGrant& drop)
{
    const Child* child = FindChild(ProcessOf(drop.process_low, drop.process_high));
    if (m_phase != Phase::Running || !m_machine.HasSession() || m_machine.Ending() ||
        m_machine.Phase() != SessionPhase::Active || child == nullptr || child->kind != Kind::App ||
        !child->confined || child->term_sent || child->kill_sent)
    {
        m_host.Log("desktop: a drop grant was refused");
        return;
    }
    m_host.GrantDrop(m_machine.SessionUser(), drop);
}

bool Supervisor::Deliver(uint64_t process, const LaunchExtras& extras, bool by_user)
{
    const Child* child = FindChild(process);
    // A confined asker could probe paths by whether they are delivered.
    if (extras.asker_confined || !AcceptsLaunch() || m_machine.Ending() ||
        m_machine.Phase() != SessionPhase::Active || child == nullptr || child->kind != Kind::App ||
        child->term_sent || child->kill_sent)
    {
        return false;
    }
    const bool confined = child->confined;
    Session::Deliver frame = {};
    frame.process_low = static_cast<uint32_t>(process);
    frame.process_high = static_cast<uint32_t>(process >> 32);
    frame.flags = by_user ? GrantByUser : 0;
    frame.asker_low = static_cast<uint32_t>(extras.asker);
    frame.asker_high = static_cast<uint32_t>(extras.asker >> 32);
    std::vector<Session::Deliver> frames;
    std::vector<DropGrant> grants;
    for (size_t index = 0; index < extras.documents.size(); ++index)
    {
        const std::string& path = extras.documents[index];
        uint64_t volume = 0;
        uint64_t node = 0;
        if (!NormalAbsolutePath(path) ||
            path.size() >= (confined ? DropGrantPathBytes : DeliverTextBytes) ||
            !m_host.IdentifyDocument(extras.descriptors[index], path.c_str(), &volume, &node))
        {
            return false;
        }
        if (confined)
        {
            const uint32_t number = UI::PortalDeliveryGrant | ++m_delivery_grant;
            DropGrant grant = {};
            grant.process_low = frame.process_low;
            grant.process_high = frame.process_high;
            grant.drag = number;
            grant.volume_low = static_cast<uint32_t>(volume);
            grant.volume_high = static_cast<uint32_t>(volume >> 32);
            grant.node_low = static_cast<uint32_t>(node);
            grant.node_high = static_cast<uint32_t>(node >> 32);
            memcpy(grant.path, path.c_str(), path.size());
            if (!ValidDropGrant(grant))
            {
                return false;
            }
            grants.push_back(grant);
            frame.grant = number;
        }
        else
        {
            memset(frame.text, 0, sizeof(frame.text));
            memcpy(frame.text, path.c_str(), path.size());
        }
        frames.push_back(frame);
    }
    if (extras.documents.empty())
    {
        // A confined app is never told a path, and a note may be one.
        if (confined || extras.note.empty() || extras.note.size() >= DeliverTextBytes)
        {
            return false;
        }
        memcpy(frame.text, extras.note.c_str(), extras.note.size());
        frames.push_back(frame);
    }
    std::vector<uint8_t> bytes;
    for (const Session::Deliver& one : frames)
    {
        uint8_t encoded[MaxFrameSize];
        const size_t size = EncodeControl(one, encoded, sizeof(encoded));
        if (size == 0)
        {
            return false;
        }
        bytes.insert(bytes.end(), encoded, encoded + size);
    }
    for (const DropGrant& grant : grants)
    {
        if (!m_host.GrantDrop(m_machine.SessionUser(), grant))
        {
            return false;
        }
    }
    if (!Enqueue(bytes.data(), bytes.size()))
    {
        return false;
    }
    Pump(m_now);
    return true;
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
    if (child.confined)
    {
        m_view_origins.erase(std::remove_if(m_view_origins.begin(), m_view_origins.end(),
                                            [this](const std::pair<std::string, uint64_t>& origin)
                                            {
                                                return FindChild(origin.second) == nullptr &&
                                                       !m_host.HasViewHolders(origin.second);
                                            }),
                             m_view_origins.end());
    }
    if (child.gate_waiting)
    {
        m_host.OpenGate(process);
    }
    if (child.kind == Kind::Compositor)
    {
        // What it sent before it ended is read first: a LockAsked in it has locked the screen, and
        // the next compositor must be told that, not the screen before.
        if (process == m_compositor && ChannelUp())
        {
            ReadChannel(now);
        }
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
    if (service != nullptr && m_phase == Phase::Running && SessionRuns())
    {
        service->ends.push_back(now);
        PruneEnds(&service->ends, now);
        service->restart_at =
            service->ends.size() > ShellFastRestarts ? now + ShellSlowRestartMs : now;
    }
    if (child.kind == Kind::Greeter && process == m_greeter_process)
    {
        m_greeter_process = 0;
        m_link.Detach();
        m_host.CloseGreeter();
        Execute(m_machine.GreeterEnded(m_greeter_number, now), now);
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
    m_portal.restart_at = NoTime;
    for (Child& child : m_children)
    {
        // Apps outlive the compositor (docs/design/compositor-restart.md); one still at its gate
        // passes it when the next compositor has its grant.
        if (child.kind == Kind::App)
        {
            child.granted = false;
            child.grant_end = UINT64_MAX;
            continue;
        }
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
        if (child.kind == Kind::App && !child.term_sent)
        {
            continue;
        }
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
    const bool waiting = std::any_of(m_children.begin(), m_children.end(), [](const Child& child)
                                     { return child.kind != Kind::App || child.term_sent; });
    if (waiting || m_phase != Phase::Cleaning)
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
    m_portal.restart_at = NoTime;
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
    // No compositor is coming for the apps.
    for (Child& child : m_children)
    {
        if (child.gate_waiting)
        {
            m_host.OpenGate(child.process);
            child.gate_waiting = false;
        }
    }
    SignalApps(false);
    m_host.PrepareLogin();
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
    m_session_wanted = false;
    m_shell.restart_at = NoTime;
    m_reader.restart_at = NoTime;
    m_portal.restart_at = NoTime;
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
    // The shell is not asked to quit: it goes once nothing is left that it could tell about.
    const bool apps_gone =
        std::all_of(m_children.begin(), m_children.end(), [](const Child& child)
                    { return child.kind == Kind::Compositor || child.kind == Kind::Shell; });
    for (Child& child : m_children)
    {
        if (!child.term_sent && apps_gone && child.kind == Kind::Shell)
        {
            child.term_sent = true;
            m_host.Signal(child.process, false);
        }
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
    m_host.Sync();
    if (m_host.Power(m_end_kind == EndKind::Restart))
    {
        Finish(0);
        return;
    }
    m_host.Log("desktop: the kernel refused to end the machine; starting again");
    // A `--user` run's session goes on, with a new shell.
    m_session_wanted = m_config.startup.forced;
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
    m_link.Detach();
    m_host.CloseGreeter();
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

bool Supervisor::GreeterWantsWrite() const
{
    return m_link.WantsWrite();
}

int64_t Supervisor::NextDeadline() const
{
    int64_t best = NoTime;
    Earliest(&best, m_machine.NextDeadline());
    for (const Child& child : m_children)
    {
        Earliest(&best, child.kill_sent ? NoTime : child.kill_at);
    }
    // A check goes on in slices: the loop comes back at once, after a look at everything else.
    Earliest(&best, m_link.Checking() ? m_now : NoTime);
    if (!m_names_bound && m_phase != Phase::Done)
    {
        Earliest(&best, m_next_name);
    }
    if (m_phase == Phase::Starting)
    {
        Earliest(&best, m_ready_by);
    }
    // An end with nothing left to wait for goes on at once.
    if ((m_phase == Phase::Starting || m_phase == Phase::Running) && m_machine.Ending() &&
        !HasChild(false))
    {
        Earliest(&best, m_now);
    }
    if (m_phase == Phase::Running)
    {
        Earliest(&best, m_ping_outstanding ? m_ping_sent_at + PingTimeoutMs : m_next_ping);
        Earliest(&best, m_shell.words.empty() || m_shell.process != 0 || !SessionRuns()
                            ? NoTime
                            : m_shell.restart_at);
        Earliest(&best, m_reader.words.empty() || m_reader.process != 0 || !SessionRuns()
                            ? NoTime
                            : m_reader.restart_at);
        Earliest(&best, m_portal.words.empty() || m_portal.process != 0 || !SessionRuns()
                            ? NoTime
                            : m_portal.restart_at);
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
        if (child.kind == Kind::App && child.app_id == app_id && !child.term_sent &&
            !child.kill_sent)
        {
            return child.process;
        }
    }
    return 0;
}

bool Supervisor::ChangeGrant(const GrantChange& change, uint32_t asker_roles, uint64_t asker,
                             bool opens_files)
{
    if (m_phase != Phase::Running || !m_session_person || !m_machine.HasSession() ||
        m_machine.Ending() || m_machine.Phase() != SessionPhase::Active)
    {
        return false;
    }
    const auto kind = static_cast<GrantChangeKind>(change.kind);
    const std::string_view app_id(change.app_id);
    if ((asker_roles & RoleSettings) == 0)
    {
        // The portal: only its check and a read-only grant, each for the very app that asked it,
        // which `desktop` launched confined and which still runs (D7).
        const Child* app = FindChild(ProcessOf(change.process_low, change.process_high));
        if ((asker_roles & RolePortal) == 0 || asker == 0 || asker != m_portal.process ||
            !(kind == GrantChangeKind::FullAccessAsked ||
              (kind == GrantChangeKind::SetFullAccess && change.changes == 0)) ||
            app == nullptr || app->kind != Kind::App || !app->confined || app->app_id != app_id ||
            app->term_sent || app->kill_sent)
        {
            m_host.Log("desktop: a grant change was refused");
            return false;
        }
    }
    else if (kind == GrantChangeKind::FullAccessAsked)
    {
        return false;
    }
    const std::string_view home = HomeOf(m_identity);
    GrantStore store;
    m_host.LoadGrants(m_machine.SessionUser(), &store);
    if (kind == GrantChangeKind::SetFullAccess && (asker_roles & RoleSettings) == 0)
    {
        // The portal never lowers what the user set in Settings.
        bool changes = false;
        if (store.FullAccessOf(app_id, &changes))
        {
            return true;
        }
    }
    const GrantChangeResult result =
        store.Change(kind, app_id, change.path, change.changes != 0, opens_files, home);
    if (!result.done)
    {
        return false;
    }
    if (kind == GrantChangeKind::FullAccessAsked)
    {
        return true;
    }
    if (!m_host.SaveGrants(m_identity, store))
    {
        m_host.Log("desktop: the grants could not be written");
        return false;
    }
    if (result.narrows)
    {
        // D9: what a running instance holds goes with it, helpers that outlived it included.
        for (Child& child : m_children)
        {
            if (child.kind == Kind::App && child.app_id == app_id && child.confined)
            {
                child.term_sent = child.kill_sent = true;
            }
        }
        for (auto origin = m_view_origins.begin(); origin != m_view_origins.end();)
        {
            if (origin->first == app_id)
            {
                m_host.EndViewHolders(origin->second);
                origin = m_view_origins.erase(origin);
            }
            else
            {
                ++origin;
            }
        }
    }
    return true;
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
    return apps + 1 + (m_shell.words.empty() ? 0 : 1) + (m_reader.words.empty() ? 0 : 1) +
           (m_portal.words.empty() ? 0 : 1);
}

Started Supervisor::Launch(const LaunchPlan& plan, bool by_user, int64_t now,
                           const LaunchExtras* extras)
{
    m_now = now;
    Started result;
    // I13: nothing of a user runs before the session is open.
    if (!AcceptsLaunch())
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
    request.rights = plan.Rights();
    for (size_t index = 0; index < plan.WordCount(); ++index)
    {
        request.words.emplace_back(plan.Word(index));
    }
    ApplyIdentity(&request);
    std::vector<std::string> granted_paths;
    if (plan.Confined())
    {
        // Without a session's user there is no folder; the app runs as `desktop` does.
        const std::string_view home = request.as_user ? HomeOf(request.identity) : "";
        AppGrants grants;
        if (request.as_user)
        {
            GrantStore store;
            m_host.LoadGrants(m_machine.SessionUser(), &store);
            for (GrantEntry& folder : store.FoldersOf(plan.AppId(), plan.OpensFiles(), home))
            {
                // A link the app could have put there would send the grant anywhere the user may
                // go (folder-grants.md 5). The default Downloads is made with the app's folders;
                // any other missing folder would fail the spawn, so it is left out (4).
                const GrantFolder found = m_host.CheckGrantFolder(folder.path, home);
                if (found == GrantFolder::Link)
                {
                    m_host.Log("desktop: a granted folder is a link or below one; left out");
                }
                else if (folder.path == DownloadsOf(home) || found == GrantFolder::Present)
                {
                    if (ValidGrantFolder(folder.path, home))
                    {
                        granted_paths.push_back(folder.path);
                    }
                    grants.folders.push_back(std::move(folder));
                }
                else
                {
                    m_host.Log("desktop: a granted folder is missing; left out");
                }
            }
            grants.full_access = store.FullAccessOf(plan.AppId(), &grants.full_changes);
            for (const char* root : FullAccessRoots)
            {
                if (grants.full_access && m_host.PathExists(root))
                {
                    grants.full_roots.emplace_back(root);
                }
            }
        }
        if (!AppView(plan, home, grants, &request.view, &request.folders))
        {
            result.status = static_cast<uint32_t>(LaunchStatus::CannotStart);
            return result;
        }
    }
    if (extras != nullptr)
    {
        if (extras->documents.size() > MaxDocuments ||
            extras->descriptors.size() != extras->documents.size())
        {
            result.status = static_cast<uint32_t>(LaunchStatus::Refused);
            return result;
        }
        GateLaunch carried;
        carried.note = extras->note;
        carried.documents = extras->documents;
        if (plan.Confined())
        {
            // A claimed path means nothing to an app that cannot reach it: the descriptor makes a
            // read-only document and the last component only titles it (security S8, item 8). A
            // blank name would show as "Untitled".
            for (std::string& name : carried.documents)
            {
                name = name.substr(name.rfind('/') + 1);
                name.insert(name.begin(), '/');
                if (!ValidDocumentName(name))
                {
                    name.clear();
                }
            }
        }
        request.gate_payload = EncodeGatePayload(carried);
        request.documents = extras->descriptors;
    }
    uint64_t process = 0;
    if (!SpawnGranted(request, Kind::App, plan.AppId(), plan.Roles(),
                      (by_user ? GrantByUser : 0) | GrantSession(), &process,
                      extras != nullptr ? extras->asker : 0))
    {
        result.status = static_cast<uint32_t>(LaunchStatus::CannotStart);
        return result;
    }
    if (Child* child = FindChild(process))
    {
        child->confined = plan.Confined();
    }
    if (plan.Confined())
    {
        m_view_origins.emplace_back(plan.AppId(), process);
    }
    // The app waits at its gate: a link swapped in after the check is caught before it runs.
    if (!granted_paths.empty() && !m_host.ViewHolds(process, granted_paths))
    {
        m_host.Log("desktop: a granted folder was resolved through a link; the app was ended");
        if (Child* child = FindChild(process))
        {
            child->term_sent = child->kill_sent = true;
        }
        m_host.Signal(process, true);
        result.status = static_cast<uint32_t>(LaunchStatus::CannotStart);
        return result;
    }
    result.process = process;
    return result;
}

EndResult Supervisor::EndSession(EndKind kind, int64_t now, bool anyway)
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
    // A `--user` run has no greeter to log out to: `desktop` ends, as in M42 (D19).
    if (m_config.startup.forced)
    {
        BeginTeardown(0, kind, now);
        return EndResult::Started;
    }
    const Commands commands = m_machine.EndAsked(static_cast<uint32_t>(kind), now, anyway);
    if (commands.empty())
    {
        return EndResult::Busy;
    }
    Execute(commands, now);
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
    return m_phase == Phase::Running && ChannelUp() && SessionRuns();
}

bool Supervisor::AdmitsUser(uint32_t uid) const
{
    return uid == 0 || (m_machine.HasSession() && uid == m_machine.SessionUser());
}

uint32_t Supervisor::SessionUser() const
{
    return m_machine.HasSession() ? m_machine.SessionUser() : 0;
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
