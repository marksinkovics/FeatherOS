#include <catch2/catch_test_macros.hpp>

#include "kernel/scheduler.h"
#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/terminal/terminal.h"
#include "support/scheduler_stubs.h"
#include "support/terminal_device.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using FeatherOS::Terminals::Terminal;
namespace User = FeatherOS::User;

namespace
{

constexpr uint64_t Group = 5;

struct Fixture
{
    Fixture() : terminal(device.Device())
    {
        TestScheduler::Reset();
        FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr});
        terminal.SetForegroundGroup(Group);
    }

    void Type(const std::string& text)
    {
        terminal.Receive(text.data(), text.size());
    }

    std::string Read(size_t capacity = 64, uint64_t group = Group)
    {
        char buffer[64];
        const uint64_t count = terminal.Read(group, buffer, capacity);
        REQUIRE_FALSE(User::IsSyscallError(count));
        return std::string(buffer, count);
    }

    TestTerminalDevice device;
    Terminal terminal;
};

bool interrupted_caller = false;
uint64_t interrupted_group = 0;
uint64_t signalled_group = 0;
int signal_sent = 0;
int signals_sent = 0;

} // namespace

TEST_CASE("a canonical read returns one edited line and echoes it")
{
    Fixture fixture;
    fixture.Type("helo\x7flo\rnext\r");
    REQUIRE(fixture.Read() == "hello\n");
    REQUIRE(fixture.device.output == "helo<BS>lo\n");
    REQUIRE_FALSE(fixture.device.cursor_visible);
    REQUIRE(fixture.Read() == "next\n");
}

TEST_CASE("the part of a line a read does not take stays for the next read")
{
    Fixture fixture;
    fixture.Type("hello\r");
    REQUIRE(fixture.Read(3) == "hel");
    fixture.terminal.SetSettings({0, 0, 0, 0}, 9);
    REQUIRE(fixture.Read(2) == "lo");
    REQUIRE(fixture.Read() == "\n");
    REQUIRE(fixture.Read() == "");
}

TEST_CASE("line editing skips escape sequences and stops at the line's capacity")
{
    Fixture fixture;
    fixture.Type("a\x1b[Ab\x1bOPc\r");
    REQUIRE(fixture.Read() == "abc\n");

    char line[4];
    fixture.Type("abcdef\r");
    REQUIRE(fixture.terminal.ReadLine(Group, "> ", line, sizeof(line)) == 3);
    REQUIRE(std::string(line) == "abc");
    REQUIRE(fixture.device.output == "abc\n> abc\n");
}

TEST_CASE("canonical mode keeps UTF-8 and erases a whole character at a time")
{
    Fixture fixture;
    fixture.Type("caf\xC3\xA9" "x\x7f\x7f" "e\xE2\x82\xAC" "\xF0\x9F\x98\x80\x7f\r");
    REQUIRE(fixture.Read() == "cafe\xE2\x82\xAC\n");
    REQUIRE(fixture.device.output == "caf\xC3\xA9x<BS><BS>e\xE2\x82\xAC\xF0\x9F\x98\x80<BS>\n");
}

TEST_CASE("canonical erase follows what the display draws for invalid bytes")
{
    Fixture fixture;
    // Each stray continuation byte is one replacement cell, and erase never goes past the start.
    fixture.Type("\x80\x80\x80\x7f\x7f\x7f\x7f\x7f" "a\x80\x80\x7f\r");
    REQUIRE(fixture.Read() == "a\x80\n");
    REQUIRE(fixture.device.output ==
            "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD<BS><BS><BS>a\xEF\xBF\xBD\xEF\xBF\xBD<BS>\n");

    // A truncated sequence is one cell, ended by the byte after it.
    fixture.device.output.clear();
    fixture.Type("\xE2\x82" "A\x7f\x7f\xF0\x9F\x98" "B\x7f\r");
    REQUIRE(fixture.Read() == "\xF0\x9F\x98\n");
    REQUIRE(fixture.device.output ==
            "\xEF\xBF\xBD" "A<BS><BS>\xEF\xBF\xBD" "B<BS>\n");

    // C0 and F5 to FF are one cell each.
    fixture.device.output.clear();
    fixture.Type("\xC0\xF5\xFF\x7f\r");
    REQUIRE(fixture.Read() == "\xC0\xF5\n");
}

TEST_CASE("canonical mode does not let bytes after an erase join into a sequence")
{
    Fixture fixture;
    fixture.Type("\xE2\x82" "A\x7f\xAC\r");
    REQUIRE(fixture.Read() == "\xE2\x82\n");
    REQUIRE(fixture.device.output == "\xEF\xBF\xBD" "A<BS>\n");

    char line[8];
    fixture.Type("\xE2\x82" "A\x7f\xAC\r");
    REQUIRE(fixture.terminal.ReadLine(Group, "", line, sizeof(line)) == 2);
    REQUIRE(std::string(line) == "\xE2\x82");
}

TEST_CASE("a sequence that ends at Enter, Ctrl+C or an escape sequence is its own cell")
{
    Fixture fixture;
    fixture.Type("a\xE2\x82\r");
    REQUIRE(fixture.Read() == "a\xE2\x82\n");
    REQUIRE(fixture.device.output == "a\xEF\xBF\xBD\n");

    fixture.device.output.clear();
    fixture.Type("x\xE2\x82\x1b[A\xAC" "b\r");
    REQUIRE(fixture.Read() == "x\xE2\x82" "b\n");
    REQUIRE(fixture.device.output == "x\xEF\xBF\xBD" "b\n");

    fixture.device.output.clear();
    fixture.Type("\xC3\x03\xC3\xA9\r");
    REQUIRE(fixture.Read() == "\xC3\xA9\n");
}

TEST_CASE("a line that fills inside a sequence takes none of it")
{
    Fixture fixture;
    char line[4];
    fixture.Type("ab\xC3\xA9" "c\r");
    REQUIRE(fixture.terminal.ReadLine(Group, "", line, sizeof(line)) == 3);
    REQUIRE(std::string(line) == "abc");

    char larger[5];
    fixture.Type("ab\xC3\xA9\xC3\xA9\xE2\x82\xAC" "z\r");
    REQUIRE(fixture.terminal.ReadLine(Group, "", larger, sizeof(larger)) == 4);
    REQUIRE(std::string(larger) == "ab\xC3\xA9");
    REQUIRE(fixture.device.output == "abc\nab\xC3\xA9\n");
}

TEST_CASE("bytes above 0x7F are kept without echo and in raw mode")
{
    Fixture fixture;
    fixture.terminal.SetSettings({User::TerminalCanonical | User::TerminalSignals, 1, 0, 0}, 3);
    fixture.Type("\xC3\xA9\x80\x7f\r");
    REQUIRE(fixture.Read() == "\xC3\xA9\n");
    REQUIRE(fixture.device.output.empty());

    fixture.terminal.SetSettings({0, 1, 0, 0}, 3);
    fixture.Type("\xC3\xA9\xFF");
    REQUIRE(fixture.Read(2) == "\xC3\xA9");
    REQUIRE(fixture.Read() == "\xFF");
}

TEST_CASE("echo off keeps typed text off the screen")
{
    Fixture fixture;
    fixture.terminal.SetSettings({User::TerminalCanonical | User::TerminalSignals, 1, 0, 0}, 3);
    fixture.Type("secret\r");
    REQUIRE(fixture.Read() == "secret\n");
    REQUIRE(fixture.device.output.empty());
}

TEST_CASE("Ctrl+C sends SIGINT to the foreground group while signals are on")
{
    Fixture fixture;
    FeatherOS::Terminals::SetProcessHooks({[](uint64_t group, int signal)
                                           {
                                               interrupted_group = group;
                                               signal_sent = signal;
                                               return true;
                                           },
                                           nullptr});
    fixture.terminal.Receive("\x03", 1);
    REQUIRE(interrupted_group == Group);
    REQUIRE(signal_sent == User::SignalInterrupt);
    REQUIRE(fixture.device.output == "^C\n");
    REQUIRE_FALSE(fixture.terminal.HasInput(Group));

    fixture.terminal.SetSettings({0, 0, 0, 0}, 3);
    fixture.terminal.Receive("\x03", 1);
    REQUIRE(fixture.Read() == "\x03");
}

TEST_CASE("Ctrl+C nobody takes discards the line being edited")
{
    Fixture fixture;
    FeatherOS::Terminals::SetProcessHooks({[](uint64_t, int) { return false; }, nullptr});
    fixture.Type("ab");
    fixture.terminal.Receive("\x03", 1);
    fixture.Type("cd\r");
    char line[16];
    REQUIRE(fixture.terminal.ReadLine(Group, "$ ", line, sizeof(line)) == 2);
    REQUIRE(std::string(line) == "cd");
    REQUIRE(fixture.device.output == "$ ab^C\n$ cd\n");
}

TEST_CASE("Ctrl+Z sends SIGTSTP to the foreground group while signals are on")
{
    Fixture fixture;
    FeatherOS::Terminals::SetProcessHooks({[](uint64_t group, int signal)
                                           {
                                               interrupted_group = group;
                                               signal_sent = signal;
                                               return true;
                                           },
                                           nullptr});
    fixture.terminal.Receive("\x1a", 1);
    REQUIRE(interrupted_group == Group);
    REQUIRE(signal_sent == User::SignalTerminalStop);
    REQUIRE(fixture.device.output == "^Z\n");
    REQUIRE_FALSE(fixture.terminal.HasInput(Group));

    signal_sent = 0;
    REQUIRE(fixture.terminal.ReceiveAvailable("a\x1a" "b", 3) == 3);
    REQUIRE(signal_sent == User::SignalTerminalStop);

    fixture.terminal.SetSettings({0, 0, 0, 0}, 3);
    signal_sent = 0;
    fixture.terminal.Receive("\x1a", 1);
    REQUIRE(signal_sent == 0);
    REQUIRE(fixture.Read() == "ab\x1a");
}

TEST_CASE("Ctrl+Z nobody takes is ignored by line editing")
{
    Fixture fixture;
    FeatherOS::Terminals::SetProcessHooks({[](uint64_t, int) { return false; }, nullptr});
    fixture.Type("ab");
    fixture.terminal.Receive("\x1a", 1);
    fixture.Type("c\r");
    REQUIRE(fixture.Read() == "abc\n");
    REQUIRE(fixture.device.output == "abc\n");
}

TEST_CASE("only the foreground group reads, but anyone takes a kept line")
{
    Fixture fixture;
    char buffer[8];
    REQUIRE(fixture.terminal.Read(Group + 1, buffer, sizeof(buffer)) ==
            User::SyscallErrorNotForeground);
    REQUIRE(fixture.terminal.ReadLine(Group + 1, "", buffer, sizeof(buffer)) ==
            User::SyscallErrorNotForeground);
    fixture.Type("hi\r");
    REQUIRE_FALSE(fixture.terminal.HasInput(Group + 1));
    REQUIRE(fixture.terminal.HasInput(Group));
    REQUIRE(fixture.Read(1) == "h");
    REQUIRE(fixture.Read(8, Group + 1) == "i\n");
}

TEST_CASE("a raw read waits for its minimum and maps Enter to a newline")
{
    Fixture fixture;
    fixture.terminal.SetSettings(
        {User::TerminalCarriageReturnToNewline | User::TerminalEcho, 3, 0, 0}, 3);
    fixture.Type("a");
    TestScheduler::on_wait = [&fixture]
    {
        fixture.Type("b\r");
        TestScheduler::on_wait = nullptr;
    };
    REQUIRE(fixture.Read() == "ab\n");
    REQUIRE(TestScheduler::wait_count == 1);
    REQUIRE(fixture.device.output == "ab\n");
    REQUIRE_FALSE(fixture.device.cursor_visible);
}

TEST_CASE("a raw read with a timeout returns what arrived once it runs out")
{
    Fixture fixture;
    fixture.terminal.SetSettings({0, 0, 5, 0}, 3);
    TestScheduler::on_wait = [] { TestScheduler::ticks = TestScheduler::last_wait_deadline.load(); };
    REQUIRE(fixture.Read() == "");
    REQUIRE(TestScheduler::last_wait_deadline == 50);

    fixture.terminal.SetSettings({0, 4, 5, 0}, 3);
    fixture.Type("xy");
    REQUIRE(fixture.Read() == "xy");
}

TEST_CASE("a signal ends a read that has no bytes yet")
{
    Fixture fixture;
    interrupted_caller = false;
    FeatherOS::Terminals::SetProcessHooks({nullptr, [] { return interrupted_caller; }});
    TestScheduler::on_wait = [] { interrupted_caller = true; };
    char buffer[8];
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) ==
            User::SyscallErrorInterrupted);

    interrupted_caller = false;
    fixture.terminal.SetSettings({0, 1, 0, 0}, 3);
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) ==
            User::SyscallErrorInterrupted);
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr});
}

TEST_CASE("a signal posted after the interrupted check ends a read without sleeping", "[R3-04]")
{
    Fixture fixture;
    static int checks;
    static bool pending;
    checks = 0;
    pending = false;
    FeatherOS::Terminals::SetProcessHooks({nullptr,
                                           []
                                           {
                                               const bool result = pending;
                                               if (++checks == 1)
                                               {
                                                   pending = true;
                                                   FeatherOS::Scheduler::WakeTask(
                                                       TestScheduler::current_task);
                                               }
                                               return result;
                                           }});
    int slept = 0;
    TestScheduler::on_wait = [&slept] { ++slept; };
    char buffer[8];
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) ==
            User::SyscallErrorInterrupted);
    REQUIRE(slept == 0);
    REQUIRE(TestScheduler::early_wakes == 1);
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr});
}

TEST_CASE("a read watching output returns once output paused")
{
    Fixture fixture;
    fixture.terminal.SetSettings({User::TerminalWakeOnOutput, 1, 0, 0}, 3);
    TestScheduler::on_wait = [&fixture]
    {
        if (fixture.device.output_count == 0)
        {
            fixture.terminal.Write("log\n", 4);
        }
        TestScheduler::ticks = TestScheduler::last_wait_deadline.load();
    };
    REQUIRE(fixture.Read() == "");
    REQUIRE(fixture.device.fresh_rows == 1);
}

TEST_CASE("the process that changed the mode keeps it until it releases it")
{
    Fixture fixture;
    const User::TerminalSettings raw = {0, 1, 0, 0};
    fixture.terminal.SetSettings(raw, 7);
    fixture.terminal.ReleaseSettings(8);
    REQUIRE(fixture.terminal.Settings().flags == 0);
    REQUIRE(fixture.device.resets == 0);
    fixture.terminal.ReleaseSettings(7);
    REQUIRE(fixture.terminal.Settings().flags == User::TerminalDefaultFlags);
    REQUIRE(fixture.device.resets == 1);

    fixture.terminal.SetSettings(raw, 7);
    fixture.terminal.SetSettings(FeatherOS::Terminals::DefaultSettings, 7);
    fixture.terminal.ReleaseSettings(7);
    REQUIRE(fixture.device.resets == 1);
}

TEST_CASE("output keeps text and escape sequences and drops other control bytes")
{
    Fixture fixture;
    const std::string text = "a\tb\x01\x7f\x1b[7mc\r\b\n";
    fixture.terminal.Write(text.data(), text.size());
    REQUIRE(fixture.device.output == "a b?\x1b[7mc\r\b\n");

    const std::string utf8 = "caf\xC3\xA9 \xE2\x86\x92 \x80\xFF";
    fixture.device.output.clear();
    fixture.terminal.Write(utf8.data(), utf8.size());
    REQUIRE(fixture.device.output == utf8);

    const std::string long_text(300, 'x');
    fixture.device.output.clear();
    fixture.terminal.Write(long_text.data(), long_text.size());
    REQUIRE(fixture.device.output == long_text);
}

TEST_CASE("the input queue is bounded and keeps a key's bytes together")
{
    Fixture fixture;
    std::string expected;
    for (uint32_t index = 0; index < 254; ++index)
    {
        const char byte = static_cast<char>('a' + index % 26);
        fixture.terminal.Receive(&byte, 1);
        expected += byte;
    }
    // Three bytes do not fit in the two left, so none of them is queued.
    fixture.Type("\x1b[A");
    fixture.Type("xy");
    expected += "xy";
    fixture.Type("z");
    REQUIRE(TestScheduler::wake_count == 255);
    fixture.terminal.SetSettings({0, 0, 0, 0}, 3);
    std::string read;
    for (std::string chunk = fixture.Read(); !chunk.empty(); chunk = fixture.Read())
    {
        read += chunk;
    }
    REQUIRE(read == expected);
}

TEST_CASE("the size and foreground group are the terminal's own")
{
    Fixture fixture;
    uint32_t rows = 0;
    uint32_t columns = 0;
    fixture.terminal.Size(&rows, &columns);
    REQUIRE((rows == 24 && columns == 80));
    fixture.terminal.SetSize(47, 128);
    fixture.terminal.Size(&rows, &columns);
    REQUIRE((rows == 47 && columns == 128));

    Terminal other(fixture.device.Device());
    REQUIRE(other.ForegroundGroup() == 0);
    REQUIRE(fixture.terminal.ForegroundGroup() == Group);
}

TEST_CASE("a size change sends SIGWINCH to the foreground group")
{
    Fixture fixture;
    signals_sent = 0;
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr,
                                           [](uint64_t group, int signal)
                                           {
                                               signalled_group = group;
                                               signal_sent = signal;
                                               ++signals_sent;
                                           }});
    fixture.terminal.SetSize(30, 100);
    REQUIRE((signals_sent == 1 && signalled_group == Group &&
             signal_sent == User::SignalWindowChange));
    fixture.terminal.SetSize(30, 100);
    REQUIRE(signals_sent == 1);
    fixture.terminal.SetForegroundGroup(0);
    fixture.terminal.SetSize(31, 100);
    REQUIRE(signals_sent == 1);
    uint32_t rows = 0;
    uint32_t columns = 0;
    fixture.terminal.Size(&rows, &columns);
    REQUIRE((rows == 31 && columns == 100));
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr});
}

TEST_CASE("a session takes a free terminal and loses it when its leader exits")
{
    TestTerminalDevice device;
    Terminal terminal(device.Device());
    REQUIRE(terminal.Session() == 0);
    REQUIRE_FALSE(terminal.Acquire(0, 3));
    REQUIRE(terminal.Acquire(3, 3));
    REQUIRE(terminal.Session() == 3);
    REQUIRE(terminal.ForegroundGroup() == 3);
    REQUIRE_FALSE(terminal.Acquire(9, 9));

    terminal.Release(9);
    REQUIRE(terminal.Session() == 3);
    terminal.Release(3);
    REQUIRE(terminal.Session() == 0);
    REQUIRE(terminal.ForegroundGroup() == 0);
    REQUIRE(terminal.Acquire(9, 9));
}

TEST_CASE("the foreground group applies only to the session the terminal controls")
{
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Acquire(3, 3));
    terminal.SetForegroundGroup(Group);
    const FeatherOS::Terminals::Caller foreground = {3, Group};
    const FeatherOS::Terminals::Caller background = {3, 7};
    const FeatherOS::Terminals::Caller outsider = {9, 9, true};
    REQUIRE(terminal.AccessGroup(foreground) == Group);
    REQUIRE(terminal.AccessGroup(background) == 7);
    REQUIRE(terminal.AccessGroup(outsider) == FeatherOS::Terminals::AnyGroup);
    REQUIRE(terminal.InForeground(FeatherOS::Terminals::AnyGroup));
    REQUIRE_FALSE(terminal.InForeground(7));

    char buffer[8];
    REQUIRE(terminal.Read(terminal.AccessGroup(background), buffer, sizeof(buffer)) ==
            User::SyscallErrorNotForeground);
    terminal.Receive("x\r", 2);
    REQUIRE_FALSE(terminal.HasInput(7));
    REQUIRE(terminal.HasInput(FeatherOS::Terminals::AnyGroup));
    REQUIRE(terminal.Read(terminal.AccessGroup(outsider), buffer, sizeof(buffer)) == 2);

    REQUIRE(terminal.ForegroundGroupFor(background) == Group);
    REQUIRE(terminal.ForegroundGroupFor(outsider) == User::SyscallErrorNotTerminal);
}

TEST_CASE("tcsetpgrp rules: the session's terminal, to a group within it")
{
    TestTerminalDevice device;
    Terminal terminal(device.Device());
    const FeatherOS::Terminals::Caller leader = {3, 3};
    const FeatherOS::Terminals::Caller member = {3, Group};
    const FeatherOS::Terminals::Caller root_leader = {3, 3, true};
    REQUIRE(terminal.ChangeForegroundGroup(root_leader, Group, true) ==
            User::SyscallErrorNotTerminal);
    REQUIRE(terminal.ChangeForegroundGroup(leader, Group, true) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.Acquire(3, 3));

    REQUIRE(terminal.ChangeForegroundGroup(leader, 1, false) == User::SyscallErrorNotPermitted);
    REQUIRE(terminal.ChangeForegroundGroup(leader, Group, true) == 0);
    REQUIRE(terminal.ForegroundGroup() == Group);
    REQUIRE(terminal.ChangeForegroundGroup(member, 3, true) == 0);
    REQUIRE(terminal.ForegroundGroup() == 3);
    REQUIRE(terminal.ChangeForegroundGroup({9, 9, true}, 9, true) ==
            User::SyscallErrorNotTerminal);
    REQUIRE(terminal.ChangeForegroundGroup({9, 9}, 9, true) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.ForegroundGroup() == 3);
}

TEST_CASE("a background group's terminal access: SIGTTOU declined goes ahead, SIGTTIN fails")
{
    using FeatherOS::Terminals::BackgroundAccess;
    using FeatherOS::Terminals::DecideBackgroundAccess;
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalInput, false, false) ==
            BackgroundAccess::Signal);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalOutput, false, false) ==
            BackgroundAccess::Signal);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalInput, true, false) ==
            BackgroundAccess::Fail);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalOutput, true, false) ==
            BackgroundAccess::Allowed);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalInput, false, true) ==
            BackgroundAccess::Fail);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalOutput, false, true) ==
            BackgroundAccess::Fail);
    REQUIRE(DecideBackgroundAccess(User::SignalTerminalOutput, true, true) ==
            BackgroundAccess::Allowed);
}

TEST_CASE("a hang-up ends reads, fails writes and detaches the session")
{
    Fixture fixture;
    static FeatherOS::Terminals::Terminal* hung_up_terminal = nullptr;
    static uint64_t hung_up_session = 0;
    hung_up_terminal = nullptr;
    hung_up_session = 0;
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr, nullptr,
                                           [](Terminal* terminal, uint64_t session)
                                           {
                                               hung_up_terminal = terminal;
                                               hung_up_session = session;
                                           }});
    REQUIRE(fixture.terminal.Acquire(4, Group));
    fixture.terminal.SetSettings({0, 1, 0, 0}, 9);
    fixture.Type("typed\r");
    // A reader waiting for more input wakes to the hang-up.
    TestScheduler::on_wait = [&fixture] { fixture.terminal.HangUp(); };
    char buffer[8];
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) == 6);
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) == 0);
    REQUIRE((hung_up_terminal == &fixture.terminal && hung_up_session == 4));
    REQUIRE(fixture.terminal.HungUp());
    REQUIRE((fixture.terminal.Session() == 0 && fixture.terminal.ForegroundGroup() == 0));
    REQUIRE_FALSE(fixture.terminal.Acquire(6, 6));

    fixture.device.output.clear();
    REQUIRE(fixture.terminal.Write("late", 4) == User::SyscallErrorInputOutput);
    REQUIRE(fixture.terminal.ReadLine(Group, "> ", buffer, sizeof(buffer)) ==
            User::SyscallErrorInputOutput);
    fixture.terminal.ReleaseSettings(9);
    REQUIRE(fixture.terminal.Settings().flags == User::TerminalDefaultFlags);
    REQUIRE((fixture.device.output.empty() && fixture.device.resets == 0));

    hung_up_session = 0;
    fixture.terminal.HangUp();
    REQUIRE(hung_up_session == 0);
    fixture.terminal.Reset(fixture.device.Device());
    REQUIRE_FALSE(fixture.terminal.HungUp());
    FeatherOS::Terminals::SetProcessHooks({nullptr, nullptr});
}

TEST_CASE("a canonical read waiting for its line ends at a hang-up")
{
    Fixture fixture;
    fixture.Type("part");
    TestScheduler::on_wait = [&fixture] { fixture.terminal.HangUp(); };
    char buffer[8];
    REQUIRE(fixture.terminal.Read(Group, buffer, sizeof(buffer)) == 0);
}

TEST_CASE("T9b: an outsider gets the group Outsider and fails every call that takes or changes",
          "[terminal]")
{
    using FeatherOS::Terminals::AnyGroup;
    using FeatherOS::Terminals::Outsider;
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Acquire(3, Group));
    const FeatherOS::Terminals::Caller member = {3, Group};
    const FeatherOS::Terminals::Caller other_session = {9, 9};
    const FeatherOS::Terminals::Caller no_session = {0, 0};
    const FeatherOS::Terminals::Caller root = {9, 9, true};
    REQUIRE(terminal.AccessGroup(member) == Group);
    REQUIRE(terminal.AccessGroup(root) == AnyGroup);
    REQUIRE(terminal.AccessGroup(other_session) == Outsider);
    REQUIRE(terminal.AccessGroup(no_session) == Outsider);
    REQUIRE(terminal.AccessGroup({0, 0, true}) == AnyGroup);

    fixture.Type("ab\r");
    char buffer[16];
    char line[16];
    REQUIRE(terminal.Read(Outsider, buffer, sizeof(buffer)) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.ReadLine(Outsider, "> ", line, sizeof(line)) == User::SyscallErrorInputOutput);
    REQUIRE_FALSE(terminal.HasInput(Outsider));
    const User::TerminalSettings raw = {0, 1, 0, 0};
    REQUIRE(terminal.SetSettings(raw, 9, Outsider) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.Settings().flags == FeatherOS::Terminals::DefaultSettings.flags);
    REQUIRE(terminal.SetSize(40, 120, Outsider) == User::SyscallErrorInputOutput);
    uint32_t rows = 0;
    uint32_t columns = 0;
    terminal.Size(&rows, &columns);
    REQUIRE((rows == 24 && columns == 80));
    REQUIRE(terminal.ChangeForegroundGroup(other_session, 9, true) ==
            User::SyscallErrorInputOutput);
    REQUIRE(terminal.ForegroundGroup() == Group);
    REQUIRE(terminal.Write("out", 3, FeatherOS::Terminals::Exempt) == 3);

    // Nothing was taken from the queue.
    REQUIRE(fixture.Read() == "ab\n");
}

TEST_CASE("T9b: a set-id child of uid 1000 is an outsider of another session's terminal",
          "[terminal][security][spawn]")
{
    using FeatherOS::Terminals::AnyGroup;
    using FeatherOS::Terminals::Outsider;
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Acquire(3, Group));

    FeatherOS::Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group = fields.real_group = fields.saved_group = 100;
    fields.permitted = fields.base = User::RightsAll;
    const FeatherOS::Security::Snapshot caller(FeatherOS::Security::Create(fields));
    REQUIRE(caller);
    const FeatherOS::Security::SetIdResult result = FeatherOS::Security::WithBits(
        *caller, {User::ModeRegular | 04755, 0, 0, true}, false);
    REQUIRE(result.reset);
    const FeatherOS::Security::Snapshot child(result.derived.credentials);
    REQUIRE(child);
    REQUIRE(child->user == 0);

    const FeatherOS::Terminals::Caller who =
        FeatherOS::Terminals::CallerFor(9, 9, child.Get());
    REQUIRE_FALSE(who.real_root);
    REQUIRE(FeatherOS::Terminals::CallerFor(9, 9, nullptr).real_root == false);
    REQUIRE(terminal.AccessGroup(who) == Outsider);
    fixture.Type("ab\r");
    char buffer[16];
    REQUIRE(terminal.Read(terminal.AccessGroup(who), buffer, sizeof(buffer)) ==
            User::SyscallErrorInputOutput);
    REQUIRE(fixture.Read() == "ab\n");
}

TEST_CASE("T9b: a hang-up raises the generation, drops the input and ends older descriptors",
          "[terminal]")
{
    using FeatherOS::Terminals::Exempt;
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Generation() == 1);
    REQUIRE(terminal.Acquire(3, Group, 1, true));
    fixture.Type("kept line\rqueued");
    char buffer[4];
    // Take part of a line, so a kept line stays.
    REQUIRE(terminal.Read({Group, 1}, buffer, 4) == 4);

    terminal.Release(9);
    REQUIRE(terminal.Generation() == 1);
    terminal.Release(3);
    REQUIRE(terminal.Generation() == 2);
    REQUIRE(terminal.Session() == 0);

    char bytes[64];
    REQUIRE(terminal.Read({Group, 1}, bytes, sizeof(bytes)) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.Write("old", 3, 1) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.Write("exempt", 6, Exempt) == 6);
    REQUIRE(fixture.device.output.find("old") == std::string::npos);
    REQUIRE(fixture.device.output.find("exempt") != std::string::npos);
    REQUIRE_FALSE(terminal.HasInput({FeatherOS::Terminals::AnyGroup, 1}));
    REQUIRE(terminal.SetSettings({0, 1, 0, 0}, 9, {FeatherOS::Terminals::AnyGroup, 1}) ==
            User::SyscallErrorInputOutput);
    REQUIRE(terminal.SetSize(40, 120, {FeatherOS::Terminals::AnyGroup, 1}) ==
            User::SyscallErrorInputOutput);
    // Neither the queue nor the kept line is left for the present generation.
    terminal.SetSettings({0, 0, 0, 0}, 9);
    REQUIRE(terminal.Read({FeatherOS::Terminals::AnyGroup, 2}, bytes, sizeof(bytes)) == 0);
    REQUIRE_FALSE(terminal.HasInput({FeatherOS::Terminals::AnyGroup, 2}));

    // A descriptor with an old stamp, one not readable, or none cannot make a controlling terminal.
    REQUIRE_FALSE(terminal.Acquire(6, 6, 1, true));
    REQUIRE_FALSE(terminal.Acquire(6, 6, 2, false));
    REQUIRE(terminal.Acquire(6, 6, 2, true));
    REQUIRE(terminal.ChangeForegroundGroup({6, 6}, 6, true, 1) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.ChangeForegroundGroup({6, 6}, 6, true, 2) == 0);
}

TEST_CASE("T9b: a hang-up ends reads that are waiting", "[terminal][concurrency]")
{
    using FeatherOS::Terminals::AnyGroup;
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Acquire(3, Group, 1, true));
    terminal.SetSettings({0, 1, 0, 0}, 3);
    std::atomic<int> waiting = 0;
    std::atomic<uint64_t> read_result = 0;
    std::atomic<uint64_t> line_result = 0;
    std::atomic<bool> done_read = false;
    std::atomic<bool> done_line = false;
    std::thread reader(
        [&]
        {
            waiting.fetch_add(1);
            char buffer[16];
            read_result = terminal.Read({AnyGroup, 1}, buffer, sizeof(buffer));
            done_read = true;
        });
    std::thread liner(
        [&]
        {
            waiting.fetch_add(1);
            char buffer[16];
            line_result = terminal.ReadLine({AnyGroup, 1}, "> ", buffer, sizeof(buffer));
            done_line = true;
        });
    while (waiting.load() < 2)
    {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    terminal.Release(3);
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!(done_read && done_line) && std::chrono::steady_clock::now() < limit)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool finished = done_read && done_line;
    // A blocked thread would hang the join, so wake it by input and report the failure after.
    if (!finished)
    {
        terminal.Receive("x\r", 2);
    }
    reader.join();
    liner.join();
    REQUIRE(finished);
    REQUIRE(read_result == User::SyscallErrorInputOutput);
    REQUIRE(line_result == User::SyscallErrorInputOutput);
}

TEST_CASE("DiscardInput drops queued input and the kept rest of a line", "[terminal]")
{
    Fixture fixture;
    fixture.Type("typed ahead");
    REQUIRE(fixture.terminal.HasInput(Group));
    REQUIRE(fixture.terminal.DiscardInput(Group) == 0);
    REQUIRE(fixture.terminal.HasInput(Group) == false);

    fixture.Type("hello\r");
    REQUIRE(fixture.Read(3) == "hel");
    REQUIRE(fixture.terminal.DiscardInput(Group) == 0);
    REQUIRE(fixture.terminal.HasInput(Group) == false);
    fixture.Type("next\r");
    REQUIRE(fixture.Read() == "next\n");
}

TEST_CASE("DiscardInput is refused to an outsider and to an older descriptor", "[terminal]")
{
    using FeatherOS::Terminals::Outsider;
    Fixture fixture;
    Terminal& terminal = fixture.terminal;
    REQUIRE(terminal.Acquire(3, Group));
    const uint64_t stamp = terminal.Generation();
    fixture.Type("keep\r");
    REQUIRE(terminal.DiscardInput(Outsider) == User::SyscallErrorInputOutput);
    REQUIRE(terminal.HasInput(Group));

    terminal.Release(3);
    REQUIRE(terminal.DiscardInput({Group, stamp}) == User::SyscallErrorInputOutput);
}
