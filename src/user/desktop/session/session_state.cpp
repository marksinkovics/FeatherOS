#include "user/desktop/session/session_state.h"

#include "user/desktop/session/greeter_wire.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/session/supervisor.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Session
{

Commands Machine::Start(const Startup& startup)
{
    Commands out;
    if (m_started)
    {
        return out;
    }
    m_started = true;
    m_forced = startup.forced;
    Add(&out, CommandKind::DeafConsole);
    if (startup.forced || startup.automatic)
    {
        m_session = true;
        m_user = startup.uid;
        NextNumber();
        Add(&out, CommandKind::SpawnCompositor);
        m_phase = SessionPhase::Active;
        Show(&out, SessionPhase::Active, 0);
        // A `desktop` that ended while locked left the consoles held.
        Hold(&out, false);
        Command start{CommandKind::StartSession};
        start.uid = m_user;
        start.session = CurrentNumber();
        out.push_back(start);
        return out;
    }
    Hold(&out, true);
    Add(&out, CommandKind::SpawnCompositor);
    Show(&out, SessionPhase::Greeting, 0);
    NeedGreeter(&out);
    return out;
}

void Machine::SetPeople(std::vector<uint32_t> uids)
{
    m_people = std::move(uids);
}

Commands Machine::Attempt(uint32_t greeter, uint32_t serial, uint32_t uid)
{
    Commands out;
    const bool asks = m_phase == SessionPhase::Greeting || m_phase == SessionPhase::Locked;
    if (!m_started || greeter != m_greeter_number || m_greeter != Greeter::Alive || !asks ||
        m_end_kind != 0)
    {
        return out;
    }
    const bool tried = m_phase == SessionPhase::Locked ? uid == m_user : IsPerson(uid);
    if (m_checking || !tried)
    {
        Refuse(&out);
        return out;
    }
    m_checking = true;
    ++m_check;
    m_check_serial = serial;
    m_check_uid = uid;
    Command check{CommandKind::Check};
    check.check = m_check;
    check.uid = uid;
    out.push_back(check);
    return out;
}

Commands Machine::CheckDone(uint32_t check, uint32_t result, uint32_t wait_ms)
{
    Commands out;
    if (!m_checking || check != m_check)
    {
        return out;
    }
    m_checking = false;
    Command verdict{CommandKind::Verdict};
    verdict.serial = m_check_serial;
    verdict.result = result;
    verdict.wait_ms = wait_ms;
    if (result != VerdictRight)
    {
        out.push_back(verdict);
        return out;
    }
    verdict.wait_ms = 0;
    if (m_phase == SessionPhase::Greeting)
    {
        m_session = true;
        m_user = m_check_uid;
        NextNumber();
        Command start{CommandKind::StartSession};
        start.uid = m_user;
        start.session = CurrentNumber();
        out.push_back(start);
    }
    Open(&out);
    out.push_back(verdict);
    EndGreeter(&out);
    return out;
}

Commands Machine::LockAsked(bool can_unlock)
{
    Commands out;
    // The compositor has closed already when it asks, and waits for a SetSession.
    if (!m_started || m_phase != SessionPhase::Active || m_screen != SessionPhase::Active)
    {
        return out;
    }
    if (m_forced && !can_unlock)
    {
        Show(&out, SessionPhase::Active, 0);
        Add(&out, CommandKind::CantLock);
        return out;
    }
    Hold(&out, true);
    Show(&out, SessionPhase::Locked, 0);
    // While the apps are being ended no greeter is wanted: the end brings one.
    if (m_end_kind == 0)
    {
        m_phase = SessionPhase::Locked;
        NeedGreeter(&out);
    }
    return out;
}

Commands Machine::EndAsked(uint32_t kind, int64_t now, bool anyway)
{
    Commands out;
    if (!m_started || m_phase != SessionPhase::Active || m_screen != SessionPhase::Active ||
        m_end_kind != 0 || kind < EndLogOut || kind > EndShutDown)
    {
        return out;
    }
    BeginEnd(&out, kind, now);
    m_end_refusable = !anyway;
    return out;
}

Commands Machine::QuitRefused()
{
    Commands out;
    if (m_end_kind == 0 || !m_end_refusable || m_phase != SessionPhase::Active ||
        m_term_at == NoDeadline)
    {
        return out;
    }
    m_end_kind = 0;
    m_term_at = NoDeadline;
    Add(&out, CommandKind::EndCancelled);
    // A lock asked for while the apps were being asked left its greeter to the end.
    if (m_screen == SessionPhase::Locked)
    {
        m_phase = SessionPhase::Locked;
        NeedGreeter(&out);
    }
    return out;
}

Commands Machine::PowerAsked(uint32_t greeter, uint32_t kind, int64_t now)
{
    Commands out;
    const bool asks = m_phase == SessionPhase::Greeting || m_phase == SessionPhase::Locked;
    if (!m_started || greeter != m_greeter_number || m_greeter != Greeter::Alive || !asks ||
        m_end_kind != 0 || (kind != EndRestart && kind != EndShutDown))
    {
        return out;
    }
    AbortCheck(&out);
    BeginEnd(&out, kind, now);
    return out;
}

Commands Machine::AppsGone()
{
    Commands out;
    if (m_end_kind == 0)
    {
        return out;
    }
    const uint32_t kind = m_end_kind;
    const bool had_session = m_session;
    m_end_kind = 0;
    m_term_at = NoDeadline;
    m_kill_at = NoDeadline;
    m_session = false;
    m_user = 0;
    // `--user` names the first session only.
    m_forced = false;
    m_phase = kind == EndLogOut ? SessionPhase::Greeting : SessionPhase::Ending;
    m_power = kind == EndLogOut ? 0 : kind;
    m_power_sent = false;
    Hold(&out, true);
    Show(&out, m_phase, 0);
    if (had_session)
    {
        Command kill{CommandKind::Kill};
        kill.target = KillTarget::Shell;
        out.push_back(kill);
    }
    NeedGreeter(&out);
    return out;
}

Commands Machine::SessionGone()
{
    Commands out;
    if (m_phase != SessionPhase::Ending || m_power_sent)
    {
        return out;
    }
    m_power_sent = true;
    Add(&out, CommandKind::Sync);
    Command power{CommandKind::Power};
    power.power = m_power;
    out.push_back(power);
    return out;
}

Commands Machine::PowerFailed()
{
    Commands out;
    if (m_phase != SessionPhase::Ending || !m_power_sent)
    {
        return out;
    }
    m_phase = SessionPhase::Greeting;
    m_power = 0;
    m_power_sent = false;
    Show(&out, SessionPhase::Greeting, 0);
    NeedGreeter(&out);
    return out;
}

Commands Machine::CompositorRestarted()
{
    Commands out;
    if (m_started)
    {
        Show(&out, m_screen, SetSessionNoFade);
    }
    return out;
}

Commands Machine::GreeterMisbehaved(uint32_t greeter)
{
    Commands out;
    if (m_started && greeter == m_greeter_number && m_greeter == Greeter::Alive)
    {
        Refuse(&out);
    }
    return out;
}

Commands Machine::GreeterEnded(uint32_t greeter, int64_t now)
{
    Commands out;
    if (greeter != m_greeter_number || m_greeter == Greeter::None)
    {
        return out;
    }
    m_greeter = Greeter::None;
    AbortCheck(&out);
    if (m_phase != SessionPhase::Active)
    {
        m_greeter_at = now + GreeterRestartMs;
    }
    m_greeter_deaths.erase(std::remove_if(m_greeter_deaths.begin(), m_greeter_deaths.end(),
                                          [now](int64_t at)
                                          { return now - at > GreeterDeathWindowMs; }),
                           m_greeter_deaths.end());
    m_greeter_deaths.push_back(now);
    // A broken greeter must not lock the user out for good. The login screen has no session to
    // end: there the greeter is just started again.
    if (m_greeter_deaths.size() >= GreeterDeathLimit && m_phase == SessionPhase::Locked &&
        m_end_kind == 0)
    {
        m_greeter_deaths.clear();
        BeginEnd(&out, EndLogOut, now);
    }
    return out;
}

Commands Machine::Tick(int64_t now)
{
    Commands out;
    if (m_greeter_at != NoDeadline && now >= m_greeter_at)
    {
        m_greeter_at = NoDeadline;
        NeedGreeter(&out);
    }
    if (m_term_at != NoDeadline && now >= m_term_at)
    {
        m_term_at = NoDeadline;
        m_kill_at = now + EndKillMs;
        Command term{CommandKind::Kill};
        term.target = KillTarget::Apps;
        out.push_back(term);
    }
    else if (m_kill_at != NoDeadline && now >= m_kill_at)
    {
        m_kill_at = NoDeadline;
        Command kill{CommandKind::Kill};
        kill.target = KillTarget::Apps;
        kill.force = true;
        out.push_back(kill);
    }
    return out;
}

int64_t Machine::NextDeadline() const
{
    int64_t next = NoDeadline;
    for (const int64_t at : {m_greeter_at, m_term_at, m_kill_at})
    {
        if (at != NoDeadline && (next == NoDeadline || at < next))
        {
            next = at;
        }
    }
    return next;
}

SessionPhase Machine::Phase() const
{
    return m_phase;
}

bool Machine::Ending() const
{
    return m_end_kind != 0;
}

bool Machine::HasSession() const
{
    return m_session;
}

uint32_t Machine::SessionUser() const
{
    return m_user;
}

uint32_t Machine::SessionNumber() const
{
    return CurrentNumber();
}

uint32_t Machine::PowerKind() const
{
    return m_power;
}

void Machine::Add(Commands* out, CommandKind kind) const
{
    out->push_back(Command{kind});
}

void Machine::Hold(Commands* out, bool on) const
{
    Command hold{CommandKind::Hold};
    hold.hold = on;
    out->push_back(hold);
}

void Machine::Show(Commands* out, SessionPhase screen, uint32_t flags)
{
    m_screen = screen;
    Command command{CommandKind::SetSession};
    command.screen.phase = static_cast<uint32_t>(screen);
    command.screen.session = CurrentNumber();
    command.screen.look = static_cast<uint32_t>(
        screen == SessionPhase::Ending ? SessionLook::Dark : SessionLook::Wallpaper);
    command.screen.flags = flags;
    out->push_back(command);
}

void Machine::Open(Commands* out)
{
    m_phase = SessionPhase::Active;
    m_greeter_at = NoDeadline;
    Show(out, SessionPhase::Active, 0);
    Hold(out, false);
}

void Machine::NeedGreeter(Commands* out)
{
    if (m_phase == SessionPhase::Active || m_greeter != Greeter::None || m_greeter_at != NoDeadline)
    {
        return;
    }
    m_greeter = Greeter::Alive;
    Command spawn{CommandKind::SpawnGreeter};
    spawn.greeter = ++m_greeter_number;
    out->push_back(spawn);
}

void Machine::EndGreeter(Commands* out)
{
    if (m_greeter == Greeter::None)
    {
        return;
    }
    m_greeter = Greeter::None;
    // One that ignored SIGTERM would keep the Lock role from the next.
    Command kill{CommandKind::Kill};
    kill.target = KillTarget::Greeter;
    kill.greeter = m_greeter_number;
    kill.force = true;
    out->push_back(kill);
}

void Machine::Refuse(Commands* out)
{
    AbortCheck(out);
    m_greeter = Greeter::Doomed;
    Command kill{CommandKind::Kill};
    kill.target = KillTarget::Greeter;
    kill.greeter = m_greeter_number;
    kill.force = true;
    out->push_back(kill);
}

void Machine::AbortCheck(Commands* out)
{
    if (!m_checking)
    {
        return;
    }
    m_checking = false;
    Command abort{CommandKind::AbortCheck};
    abort.check = m_check;
    out->push_back(abort);
}

void Machine::BeginEnd(Commands* out, uint32_t kind, int64_t now)
{
    m_end_kind = kind;
    m_end_refusable = false;
    m_term_at = now + EndGraceMs;
    m_kill_at = NoDeadline;
    Add(out, CommandKind::EndClients);
}

bool Machine::IsPerson(uint32_t uid) const
{
    return std::find(m_people.begin(), m_people.end(), uid) != m_people.end();
}

uint32_t Machine::NextNumber()
{
    m_number = m_number % MaxSessionNumber + 1;
    return m_number;
}

uint32_t Machine::CurrentNumber() const
{
    return m_session && !m_forced ? m_number : 0;
}

} // namespace FeatherOS::Desktop::Session
