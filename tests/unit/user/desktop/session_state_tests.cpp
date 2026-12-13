#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/greeter_wire.h"
#include "user/desktop/session/session_state.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/session/supervisor.h"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Session;

namespace
{

constexpr uint32_t PersonUid = 1000;

// A machine whose greeter was sent two people.
struct Known : Machine
{
    Known()
    {
        SetPeople({PersonUid, PersonUid + 1});
    }
};

// One word a command, in order, so that a row of the table reads as one line.
std::string Text(const Commands& commands)
{
    static const char* const Phases[] = {"?", "greeting", "active", "locked", "ending"};
    std::string out;
    for (const Command& command : commands)
    {
        if (!out.empty())
        {
            out += ' ';
        }
        switch (command.kind)
        {
        case CommandKind::DeafConsole:
            out += "deaf";
            break;
        case CommandKind::SpawnCompositor:
            out += "compositor";
            break;
        case CommandKind::Hold:
            out += command.hold ? "hold" : "release";
            break;
        case CommandKind::SetSession:
            out += std::string("set:") + Phases[command.screen.phase] + ':' +
                   std::to_string(command.screen.session);
            if (command.screen.look == static_cast<uint32_t>(SessionLook::Dark))
            {
                out += ":dark";
            }
            if ((command.screen.flags & SetSessionNoFade) != 0)
            {
                out += ":nofade";
            }
            break;
        case CommandKind::SpawnGreeter:
            out += "greeter:" + std::to_string(command.greeter);
            break;
        case CommandKind::StartSession:
            out += "start:" + std::to_string(command.uid) + ':' + std::to_string(command.session);
            break;
        case CommandKind::Check:
            out += "check:" + std::to_string(command.check) + ':' + std::to_string(command.uid);
            break;
        case CommandKind::AbortCheck:
            out += "abort:" + std::to_string(command.check);
            break;
        case CommandKind::Verdict:
            out += "verdict:" + std::to_string(command.serial) + ':' +
                   std::to_string(command.result) + ':' + std::to_string(command.wait_ms);
            break;
        case CommandKind::EndCancelled:
            out += "cancelled";
            break;
        case CommandKind::EndClients:
            out += "endclients";
            break;
        case CommandKind::Kill:
            out += command.target == KillTarget::Greeter ? "kill-greeter"
                   : command.target == KillTarget::Shell ? "kill-shell"
                                                         : "kill-apps";
            if (command.force)
            {
                out += "!";
            }
            break;
        case CommandKind::CantLock:
            out += "cantlock";
            break;
        case CommandKind::Sync:
            out += "sync";
            break;
        case CommandKind::Power:
            out += "power:" + std::to_string(command.power);
            break;
        }
    }
    return out;
}

Startup WithPassword()
{
    return Startup{PersonUid, false, false};
}

void Login(Machine& machine, uint32_t greeter)
{
    const Commands asked = machine.Attempt(greeter, 1, PersonUid);
    REQUIRE(asked.size() == 1);
    machine.CheckDone(asked[0].check, VerdictRight, 0);
    REQUIRE(machine.Phase() == SessionPhase::Active);
}

// A machine at the desktop after one login; greeter 1 was used.
void AtDesk(Machine& machine)
{
    machine.Start(WithPassword());
    Login(machine, 1);
}

} // namespace

TEST_CASE("session.state: the start, with and without a password", "[session][state]")
{
    Known asks;
    CHECK(Text(asks.Start(WithPassword())) == "deaf hold compositor set:greeting:0 greeter:1");
    CHECK(asks.Phase() == SessionPhase::Greeting);
    CHECK_FALSE(asks.HasSession());

    Known open;
    CHECK(Text(open.Start({PersonUid, true, false})) ==
          "deaf compositor set:active:1 release start:1000:1");
    CHECK(open.Phase() == SessionPhase::Active);
    CHECK(open.SessionUser() == PersonUid);
    CHECK(Text(open.Start({PersonUid, true, false})).empty());

    Known forced;
    CHECK(Text(forced.Start({0, false, true})) == "deaf compositor set:active:0 release start:0:0");

    Known early;
    CHECK(early.Attempt(0, 1, PersonUid).empty());
    CHECK(early.LockAsked(true).empty());
    CHECK(early.CompositorRestarted().empty());
    CHECK(early.GreeterEnded(0, 0).empty());
    CHECK(early.Tick(100000).empty());
}

TEST_CASE("session.state: login, lock and unlock", "[session][state]")
{
    Known machine;
    machine.Start(WithPassword());
    CHECK(Text(machine.Attempt(1, 7, PersonUid)) == "check:1:1000");
    CHECK(Text(machine.CheckDone(1, VerdictWrong, 0)) == "verdict:7:1:0");
    CHECK(machine.Phase() == SessionPhase::Greeting);
    for (const uint32_t result : {VerdictWait, VerdictUnavailable, VerdictBusy})
    {
        const Commands asked = machine.Attempt(1, 8, PersonUid);
        REQUIRE(asked.size() == 1);
        CHECK(Text(machine.CheckDone(asked[0].check, result, 500)) ==
              "verdict:8:" + std::to_string(result) + ":500");
        CHECK(machine.Phase() == SessionPhase::Greeting);
    }
    CHECK(Text(machine.Attempt(1, 9, PersonUid)) == "check:5:1000");
    CHECK(Text(machine.CheckDone(5, VerdictRight, 0)) ==
          "start:1000:1 set:active:1 release verdict:9:0:0 kill-greeter!");
    CHECK(machine.Phase() == SessionPhase::Active);
    CHECK(machine.CheckDone(5, VerdictRight, 0).empty());
    CHECK(machine.Attempt(1, 10, PersonUid).empty());
    CHECK(machine.GreeterEnded(1, 100).empty());
    CHECK(machine.NextDeadline() == -1);

    CHECK(Text(machine.LockAsked(true)) == "hold set:locked:1 greeter:2");
    CHECK(machine.Phase() == SessionPhase::Locked);
    CHECK(machine.LockAsked(true).empty());
    CHECK(machine.EndAsked(EndLogOut, 0).empty());
    CHECK(machine.Attempt(1, 1, PersonUid).empty());
    CHECK(Text(machine.Attempt(2, 3, PersonUid)) == "check:6:1000");
    CHECK(Text(machine.CheckDone(6, VerdictWrong, 0)) == "verdict:3:1:0");
    CHECK(Text(machine.Attempt(2, 4, PersonUid)) == "check:7:1000");
    CHECK(Text(machine.CheckDone(7, VerdictRight, 0)) ==
          "set:active:1 release verdict:4:0:0 kill-greeter!");
    CHECK(machine.Phase() == SessionPhase::Active);
}

TEST_CASE("session.state: one check at a time, and only for the session's user", "[session][state]")
{
    Known machine;
    AtDesk(machine);
    machine.LockAsked(true);
    CHECK(Text(machine.Attempt(2, 1, PersonUid + 1)) == "kill-greeter!");
    CHECK(machine.Attempt(2, 2, PersonUid).empty());
    CHECK(machine.PowerAsked(2, EndRestart, 0).empty());
    CHECK(machine.GreeterEnded(2, 5000).empty());
    CHECK(machine.NextDeadline() == 5000 + GreeterRestartMs);
    CHECK(machine.Tick(5999).empty());
    CHECK(Text(machine.Tick(6000)) == "greeter:3");

    CHECK(Text(machine.Attempt(3, 1, PersonUid)) == "check:2:1000");
    CHECK(Text(machine.Attempt(3, 2, PersonUid)) == "abort:2 kill-greeter!");
    CHECK(machine.CheckDone(2, VerdictRight, 0).empty());
    CHECK(machine.Phase() == SessionPhase::Locked);
}

TEST_CASE("session.state: at the login screen only a person's uid is tried", "[session][state]")
{
    Machine none;
    none.Start(WithPassword());
    CHECK(Text(none.Attempt(1, 1, PersonUid)) == "kill-greeter!");

    Known machine;
    machine.Start(WithPassword());
    CHECK(Text(machine.Attempt(1, 1, PersonUid + 2)) == "kill-greeter!");
    CHECK(machine.Attempt(1, 2, PersonUid).empty());
    machine.GreeterEnded(1, 0);
    machine.Tick(GreeterRestartMs);
    CHECK(Text(machine.Attempt(2, 1, PersonUid + 1)) == "check:1:1001");
    machine.CheckDone(1, VerdictWrong, 0);
    machine.SetPeople({PersonUid});
    CHECK(Text(machine.Attempt(2, 2, PersonUid + 1)) == "kill-greeter!");
}

TEST_CASE("session.state: S7-3: five greeter deaths in 10 s while locked end the session",
          "[session][state]")
{
    const auto locked = [](Known& machine)
    {
        machine.Start(WithPassword());
        const Commands asked = machine.Attempt(1, 1, PersonUid);
        REQUIRE(asked.size() == 1);
        machine.CheckDone(asked[0].check, VerdictRight, 0);
        machine.LockAsked(true);
    };
    // The greeter that lives after the lock is number 2.
    const auto die = [](Known& machine, uint32_t number, int64_t now)
    {
        const std::string commands = Text(machine.GreeterEnded(number, now));
        machine.Tick(now + GreeterRestartMs);
        return commands;
    };

    Known broken;
    locked(broken);
    for (uint32_t number = 2; number < 6; ++number)
    {
        CHECK(die(broken, number, (number - 2) * 2500).empty());
    }
    CHECK_FALSE(broken.Ending());
    CHECK(die(broken, 6, GreeterDeathWindowMs) == "endclients");
    CHECK(broken.Ending());
    CHECK(broken.Phase() == SessionPhase::Locked);
    // No second end for the deaths that follow, and no password is tried meanwhile.
    for (uint32_t number = 7; number < 13; ++number)
    {
        CHECK(die(broken, number, 10000 + number).empty());
    }
    CHECK(broken.Attempt(13, 1, PersonUid).empty());
    broken.AppsGone();
    CHECK(broken.Phase() == SessionPhase::Greeting);
    CHECK_FALSE(broken.HasSession());

    // One death a window too old: five, but not within 10 s.
    Known slow;
    locked(slow);
    CHECK(die(slow, 2, 0).empty());
    for (uint32_t number = 3; number < 7; ++number)
    {
        CHECK(die(slow, number, GreeterDeathWindowMs + 1 + number).empty());
    }
    CHECK_FALSE(slow.Ending());
}

TEST_CASE("session.state: a refusal to quit cancels an end the shell asked for", "[session][state]")
{
    Known machine;
    machine.Start({0, false, true});
    CHECK(machine.QuitRefused().empty());
    machine.EndAsked(EndRestart, 0);
    CHECK(Text(machine.QuitRefused()) == "cancelled");
    CHECK_FALSE(machine.Ending());
    CHECK(machine.NextDeadline() == -1);
    // Once SIGTERM has gone, it is too late.
    machine.EndAsked(EndLogOut, 0);
    machine.Tick(5000);
    CHECK(machine.QuitRefused().empty());
    CHECK(machine.Ending());
}

TEST_CASE("session.state: a refusal does not cancel an end asked for anyway", "[session][state]")
{
    Known machine;
    machine.Start({0, false, true});
    machine.EndAsked(EndLogOut, 0, true);
    CHECK(machine.QuitRefused().empty());
    CHECK(machine.Ending());
}

TEST_CASE("session.state: an end cancelled after a lock was asked for gets the lock's greeter",
          "[session][state]")
{
    Known machine;
    machine.Start({0, false, true});
    machine.EndAsked(EndLogOut, 0);
    machine.LockAsked(true);
    CHECK(Text(machine.QuitRefused()) == "cancelled greeter:1");
    CHECK(machine.Phase() == SessionPhase::Locked);
}

TEST_CASE("session.state: `--user` names the first session only", "[session][state]")
{
    Known machine;
    machine.Start({0, false, true});
    machine.EndAsked(EndLogOut, 0);
    machine.AppsGone();
    const Commands asked = machine.Attempt(1, 1, PersonUid);
    REQUIRE(asked.size() == 1);
    CHECK(Text(machine.CheckDone(asked[0].check, VerdictRight, 0))
              .starts_with("start:1000:2 set:active:2"));
    CHECK(Text(machine.LockAsked(false)) == "hold set:locked:2 greeter:2");
}

TEST_CASE("session.state: a greeter that ends is started again after 1 s", "[session][state]")
{
    Known machine;
    machine.Start(WithPassword());
    machine.Attempt(1, 1, PersonUid);
    CHECK(Text(machine.GreeterEnded(1, 100)) == "abort:1");
    CHECK(machine.GreeterEnded(1, 200).empty());
    CHECK(machine.CheckDone(1, VerdictRight, 0).empty());
    CHECK(machine.NextDeadline() == 1100);
    CHECK(Text(machine.Tick(1100)) == "greeter:2");
    CHECK(machine.GreeterEnded(1, 1200).empty());
    // No doubling: every death waits the same. At the login screen there is no session to end,
    // however often the greeter dies.
    for (uint32_t number = 2; number < 8; ++number)
    {
        CHECK(machine.GreeterEnded(number, 10000).empty());
        CHECK(machine.NextDeadline() == 11000);
        CHECK(Text(machine.Tick(11000)) == "greeter:" + std::to_string(number + 1));
    }
    CHECK(machine.Phase() == SessionPhase::Greeting);
}

TEST_CASE("session.state: a log out asked by the shell", "[session][state]")
{
    Known machine;
    AtDesk(machine);
    CHECK(machine.EndAsked(0, 100).empty());
    CHECK(machine.EndAsked(4, 100).empty());
    CHECK(Text(machine.EndAsked(EndLogOut, 100)) == "endclients");
    CHECK(machine.Ending());
    CHECK(machine.Phase() == SessionPhase::Active);
    CHECK(machine.EndAsked(EndShutDown, 200).empty());
    CHECK(machine.NextDeadline() == 100 + EndGraceMs);
    CHECK(machine.Tick(99 + EndGraceMs).empty());
    CHECK(Text(machine.Tick(100 + EndGraceMs)) == "kill-apps");
    CHECK(machine.NextDeadline() == 100 + EndGraceMs + EndKillMs);
    CHECK(Text(machine.Tick(100 + EndGraceMs + EndKillMs)) == "kill-apps!");
    CHECK(machine.NextDeadline() == -1);
    CHECK(Text(machine.AppsGone()) == "hold set:greeting:0 kill-shell greeter:2");
    CHECK(machine.Phase() == SessionPhase::Greeting);
    CHECK_FALSE(machine.HasSession());
    CHECK_FALSE(machine.Ending());
    CHECK(machine.AppsGone().empty());
    CHECK(machine.SessionGone().empty());
    // The next session has the next number.
    machine.Attempt(2, 1, PersonUid);
    CHECK(Text(machine.CheckDone(2, VerdictRight, 0)).starts_with("start:1000:2 set:active:2"));
}

TEST_CASE("session.state: no start-up login after a log out", "[session][state]")
{
    Known machine;
    machine.Start({PersonUid, true, false});
    machine.EndAsked(EndLogOut, 0);
    CHECK(Text(machine.AppsGone()) == "hold set:greeting:0 kill-shell greeter:1");
    CHECK(machine.Start({PersonUid, true, false}).empty());
    CHECK(Text(machine.CompositorRestarted()) == "set:greeting:0:nofade");
    CHECK(machine.Tick(100000).empty());
    CHECK(machine.Phase() == SessionPhase::Greeting);
}

TEST_CASE("session.state: the automatic login opens a session for the start only", "[session][state]")
{
    Known machine;
    CHECK(Text(machine.Start({PersonUid, true, false})) ==
          "deaf compositor set:active:1 release start:1000:1");
    machine.EndAsked(EndLogOut, 0);
    machine.AppsGone();
    CHECK(machine.Phase() == SessionPhase::Greeting);
    // Nothing but a Right verdict opens the screen again.
    CHECK(machine.Tick(100000).empty());
    CHECK(Text(machine.CompositorRestarted()) == "set:greeting:0:nofade");
    CHECK(machine.Phase() == SessionPhase::Greeting);
}

TEST_CASE("session.state: restart and shut down, from the shell and the greeter",
          "[session][state]")
{
    Known shell;
    AtDesk(shell);
    shell.EndAsked(EndRestart, 0);
    CHECK(shell.SessionGone().empty());
    CHECK(Text(shell.AppsGone()) == "hold set:ending:0:dark kill-shell greeter:2");
    CHECK(shell.Phase() == SessionPhase::Ending);
    CHECK(shell.LockAsked(true).empty());
    CHECK(shell.EndAsked(EndLogOut, 0).empty());
    CHECK(shell.Attempt(2, 1, PersonUid).empty());
    CHECK(shell.PowerAsked(2, EndShutDown, 0).empty());
    CHECK(Text(shell.SessionGone()) == "sync power:2");
    CHECK(shell.SessionGone().empty());
    CHECK(Text(shell.PowerFailed()) == "set:greeting:0");
    CHECK(shell.Phase() == SessionPhase::Greeting);
    CHECK(shell.PowerFailed().empty());

    Known greeting;
    greeting.Start(WithPassword());
    greeting.Attempt(1, 1, PersonUid);
    CHECK(greeting.PowerAsked(1, EndLogOut, 0).empty());
    CHECK(greeting.PowerAsked(0, EndShutDown, 0).empty());
    CHECK(Text(greeting.PowerAsked(1, EndShutDown, 0)) == "abort:1 endclients");
    CHECK(greeting.CheckDone(1, VerdictRight, 0).empty());
    CHECK(greeting.Attempt(1, 2, PersonUid).empty());
    CHECK(greeting.PowerAsked(1, EndRestart, 0).empty());
    CHECK(Text(greeting.AppsGone()) == "hold set:ending:0:dark");
    CHECK(Text(greeting.SessionGone()) == "sync power:3");

    Known locked;
    AtDesk(locked);
    locked.LockAsked(true);
    CHECK(Text(locked.PowerAsked(2, EndRestart, 0)) == "endclients");
    CHECK(locked.Phase() == SessionPhase::Locked);
    CHECK(locked.Attempt(2, 1, PersonUid).empty());
    CHECK(Text(locked.AppsGone()) == "hold set:ending:0:dark kill-shell");
    CHECK(Text(locked.SessionGone()) == "sync power:2");
    // PowerFailed ends at the login screen with the greeter that is there.
    CHECK(Text(locked.PowerFailed()) == "set:greeting:0");
}

TEST_CASE("session.state: a lock while the apps are being ended", "[session][state]")
{
    Known machine;
    AtDesk(machine);
    machine.EndAsked(EndLogOut, 0);
    CHECK(Text(machine.LockAsked(true)) == "hold set:locked:1");
    CHECK(machine.LockAsked(true).empty());
    CHECK(Text(machine.CompositorRestarted()) == "set:locked:1:nofade");
    CHECK(Text(machine.AppsGone()) == "hold set:greeting:0 kill-shell greeter:2");
}

TEST_CASE("session.state: the compositor and a `--user` run", "[session][state]")
{
    Known machine;
    AtDesk(machine);
    CHECK(Text(machine.CompositorRestarted()) == "set:active:1:nofade");
    machine.LockAsked(false);
    CHECK(machine.Phase() == SessionPhase::Locked);
    CHECK(Text(machine.CompositorRestarted()) == "set:locked:1:nofade");

    Known forced;
    forced.Start({0, false, true});
    CHECK(Text(forced.LockAsked(false)) == "set:active:0 cantlock");
    CHECK(forced.Phase() == SessionPhase::Active);
    CHECK(Text(forced.LockAsked(true)) == "hold set:locked:0 greeter:1");
}

TEST_CASE("session.state: the session's number goes round from 1 to 255", "[session][state]")
{
    Known machine;
    machine.Start({PersonUid, true, false});
    uint32_t greeter = 1;
    for (uint32_t session = 2; session <= 258; ++session)
    {
        machine.EndAsked(EndLogOut, 0);
        machine.AppsGone();
        const Commands asked = machine.Attempt(greeter++, 1, PersonUid);
        REQUIRE(asked.size() == 1);
        const Commands opened = machine.CheckDone(asked[0].check, VerdictRight, 0);
        REQUIRE(opened[0].session == (session - 1) % 255 + 1);
    }
}

TEST_CASE("session.state: 100000 random orders of events", "[session][state]")
{
    std::mt19937 random(2043);
    const auto chance = [&](unsigned percent) { return random() % 100 < percent; };
    size_t logins = 0;
    size_t unlocks = 0;
    size_t powers = 0;
    for (int round = 0; round < 100000; ++round)
    {
        Known machine;
        const bool automatic = chance(20);
        const bool forced = chance(10);
        // The model: whether the screen may be open, from what went in alone.
        bool may_open = false;
        bool held = false;
        bool started = false;
        uint32_t screen = 0;
        uint32_t greeter = 0;
        uint32_t check = 0;
        uint32_t last_check = 0;
        uint32_t check_uid = 0;
        uint32_t session_user = 0;
        int64_t now = 0;
        for (int step = 0; step < 40; ++step)
        {
            now += random() % 1500;
            Commands commands;
            const uint32_t from = chance(90) ? greeter : random() % 4;
            const uint32_t uid = chance(85) ? PersonUid : PersonUid + 1 + random() % 2;
            const unsigned event = step == 0 && chance(90) ? 0 : random() % 12;
            bool right = false;
            switch (event)
            {
            case 0:
                commands = machine.Start({PersonUid, automatic, forced});
                if (!started && (automatic || forced))
                {
                    may_open = true;
                    session_user = PersonUid;
                }
                started = true;
                break;
            case 1:
                commands = machine.Attempt(from, random(), uid);
                break;
            case 2:
            {
                const uint32_t done = chance(85) ? last_check : random() % 5;
                const uint32_t result = chance(50) ? VerdictRight : 1 + random() % 4;
                right = result == VerdictRight && done == check && check != 0 &&
                        (session_user == 0 || session_user == check_uid);
                if (right)
                {
                    may_open = true;
                    session_user = check_uid;
                }
                if (done == check)
                {
                    check = 0;
                }
                commands = machine.CheckDone(done, result, 0);
                break;
            }
            case 3:
                commands = machine.LockAsked(chance(70));
                break;
            case 4:
                commands = machine.EndAsked(random() % 5, now);
                break;
            case 5:
                commands = machine.PowerAsked(from, random() % 5, now);
                break;
            case 6:
                commands = machine.AppsGone();
                break;
            case 7:
                commands = machine.SessionGone();
                break;
            case 8:
                commands = machine.PowerFailed();
                break;
            case 9:
                commands = machine.CompositorRestarted();
                break;
            case 10:
                commands = machine.GreeterEnded(from, now);
                break;
            default:
                commands = machine.Tick(now);
                break;
            }
            bool opened = false;
            bool synced = false;
            for (const Command& command : commands)
            {
                switch (command.kind)
                {
                case CommandKind::SetSession:
                    screen = command.screen.phase;
                    if (screen == static_cast<uint32_t>(SessionPhase::Active))
                    {
                        REQUIRE(may_open);
                        opened = true;
                    }
                    else
                    {
                        REQUIRE(held);
                        // A closed screen needs a new reason to open, but a resend and a lock
                        // keep the session.
                        may_open = false;
                    }
                    if (command.screen.phase == static_cast<uint32_t>(SessionPhase::Greeting) ||
                        command.screen.phase == static_cast<uint32_t>(SessionPhase::Ending))
                    {
                        if (command.screen.session == 0)
                        {
                            session_user = 0;
                        }
                    }
                    REQUIRE(ValidSetSession(command.screen));
                    break;
                case CommandKind::Hold:
                    if (!command.hold)
                    {
                        REQUIRE(screen == static_cast<uint32_t>(SessionPhase::Active));
                    }
                    held = command.hold;
                    break;
                case CommandKind::SpawnGreeter:
                    REQUIRE(held);
                    REQUIRE(screen != static_cast<uint32_t>(SessionPhase::Active));
                    greeter = command.greeter;
                    break;
                case CommandKind::StartSession:
                    REQUIRE(may_open);
                    REQUIRE(command.uid == session_user);
                    logins += right ? 1 : 0;
                    break;
                case CommandKind::Check:
                    REQUIRE(check == 0);
                    REQUIRE((command.uid == PersonUid || command.uid == PersonUid + 1));
                    check = command.check;
                    last_check = command.check;
                    check_uid = command.uid;
                    break;
                case CommandKind::AbortCheck:
                    REQUIRE(command.check == check);
                    check = 0;
                    break;
                case CommandKind::Verdict:
                    if (command.result == VerdictRight)
                    {
                        REQUIRE(opened);
                        ++unlocks;
                    }
                    break;
                case CommandKind::Sync:
                    synced = true;
                    break;
                case CommandKind::Power:
                    REQUIRE(synced);
                    ++powers;
                    break;
                default:
                    break;
                }
            }
        }
    }
    // The orders reach the states the rules are about.
    CHECK(logins > 1000);
    CHECK(unlocks > logins);
    CHECK(powers > 1000);
}
