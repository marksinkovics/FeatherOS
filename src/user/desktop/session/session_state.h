#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_STATE_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_STATE_H

#include "user/desktop/session/control.h"

#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace FeatherOS::Desktop::Session
{

constexpr int64_t GreeterRestartMs = 1000;
// This many ends of the greeter within that time, while locked, end the session (security S7-3).
constexpr size_t GreeterDeathLimit = 5;
constexpr int64_t GreeterDeathWindowMs = 10000;

enum class CommandKind : uint8_t
{
    DeafConsole,     // tty1
    SpawnCompositor, // the first one; later ones are the supervisor's own
    Hold,            // the consoles' hold, on or off (`hold`)
    SetSession,      // `screen`, for the compositor
    SpawnGreeter,    // `greeter`
    StartSession,    // `uid`, `session`
    Check,           // `check`, `uid`: the password of the Attempt just handed in
    AbortCheck,      // `check`
    Verdict,         // `serial`, `result`, `wait_ms`, for the greeter
    EndClients,
    Kill, // `target`; `force`: SIGKILL, else asked to end
    // The end of the session is off.
    EndCancelled,
    CantLock, // the account has no password to open with: a notification
    Sync,
    Power, // `power`: EndRestart or EndShutDown
};

enum class KillTarget : uint8_t
{
    Greeter,
    Shell,
    Apps, // every program of the session but the shell
};

// Only the fields its kind names mean anything.
struct Command
{
    CommandKind kind;
    bool hold = false;
    bool force = false;
    KillTarget target = KillTarget::Greeter;
    Session::SetSession screen = {};
    uint32_t greeter = 0;
    uint32_t uid = 0;
    uint32_t session = 0;
    uint32_t check = 0;
    uint32_t serial = 0;
    uint32_t result = 0;
    uint32_t wait_ms = 0;
    uint32_t power = 0;
};

using Commands = std::vector<Command>;

struct Startup
{
    uint32_t uid = 0;       // the person; meaningless unless one of the two below
    bool automatic = false; // the start-up login applies (the marker and autologin=, C4)
    bool forced = false;    // `--user`
};

// The session's phase (M43 1.1): events in, commands out, in the order they are to be carried out.
// It holds no password and calls nothing. SetSession(Active) leaves it only after a Right result
// for the user in question, after the start-up login, or again for a screen that is open already.
//
// The caller's part: an Attempt or Power only from the channel of the greeter whose number it
// passes; AppsGone and SessionGone whenever that is so, also if it was so already when the wait
// began; the compositor's channel read to its end before CompositorRestarted, or a LockAsked in it
// is answered after the new compositor was told the old screen; a Kill of the greeter takes back
// its grant then and there, before a later greeter is granted (the compositor has one Lock holder).
class Machine
{
public:
    // Once for a process; every other event before it does nothing.
    Commands Start(const Startup& startup);

    // The Persons last sent to the greeter: at the login screen no other uid is tried.
    void SetPeople(std::vector<uint32_t> uids);
    Commands Attempt(uint32_t greeter, uint32_t serial, uint32_t uid);
    // `result` is a GreeterVerdict's. A check that was aborted or replaced is ignored.
    Commands CheckDone(uint32_t check, uint32_t result, uint32_t wait_ms);
    // `can_unlock` is looked at in a `--user` run only.
    Commands LockAsked(bool can_unlock);
    // EndSession from the Shell process; `kind` is session_wire.h's.
    Commands EndAsked(uint32_t kind, int64_t now, bool anyway = false);
    // An application would not quit. Nothing once the end has gone past asking.
    Commands QuitRefused();
    // Power from the greeter.
    Commands PowerAsked(uint32_t greeter, uint32_t kind, int64_t now);
    // No program of the session but the shell is left.
    Commands AppsGone();
    // No program of the session is left.
    Commands SessionGone();
    // `sync` or `reboot` failed.
    Commands PowerFailed();
    Commands CompositorRestarted();
    // The greeter sent what its channel may not carry (greeter_link.h's Violation).
    Commands GreeterMisbehaved(uint32_t greeter);
    Commands GreeterEnded(uint32_t greeter, int64_t now);
    Commands Tick(int64_t now);

    // The absolute time Tick next needs to run at, -1 for none.
    int64_t NextDeadline() const;

    SessionPhase Phase() const;
    // The apps are being ended; the phase changes at AppsGone.
    bool Ending() const;
    // The user whose session is open or locked.
    bool HasSession() const;
    uint32_t SessionUser() const;
    // The number grants of this session carry; 0 for none and for a `--user` run.
    uint32_t SessionNumber() const;
    // Phase::Ending: EndRestart or EndShutDown; else 0.
    uint32_t PowerKind() const;

private:
    static constexpr int64_t NoDeadline = -1;

    enum class Greeter : uint8_t
    {
        None,
        Alive,
        Doomed, // killed for what it sent; its end is still to come
    };

    void Add(Commands* out, CommandKind kind) const;
    void Hold(Commands* out, bool on) const;
    void Show(Commands* out, SessionPhase screen, uint32_t flags);
    void Open(Commands* out);
    void NeedGreeter(Commands* out);
    void EndGreeter(Commands* out);
    void Refuse(Commands* out);
    void AbortCheck(Commands* out);
    void BeginEnd(Commands* out, uint32_t kind, int64_t now);
    bool IsPerson(uint32_t uid) const;
    uint32_t NextNumber();
    uint32_t CurrentNumber() const;

    bool m_started = false;
    bool m_forced = false;
    SessionPhase m_phase = SessionPhase::Greeting;
    // What the compositor was last told, which a lock during an end makes differ from the phase.
    SessionPhase m_screen = SessionPhase::Greeting;

    bool m_session = false;
    uint32_t m_user = 0;
    uint32_t m_number = 0;
    std::vector<uint32_t> m_people;

    uint32_t m_end_kind = 0; // 0: nothing is ending
    bool m_end_refusable = false;
    int64_t m_term_at = NoDeadline;
    int64_t m_kill_at = NoDeadline;
    uint32_t m_power = 0;
    bool m_power_sent = false;

    Greeter m_greeter = Greeter::None;
    uint32_t m_greeter_number = 0;
    int64_t m_greeter_at = NoDeadline;
    std::vector<int64_t> m_greeter_deaths;

    bool m_checking = false;
    uint32_t m_check = 0;
    uint32_t m_check_serial = 0;
    uint32_t m_check_uid = 0;
};

} // namespace FeatherOS::Desktop::Session

#endif
