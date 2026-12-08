#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/console_keeper.h"

#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Desktop::Session;

class FakeTerminal final : public Terminal
{
public:
    bool Save() override
    {
        calls.push_back("save");
        return save_ok;
    }
    bool MakeDeaf() override
    {
        calls.push_back("deaf");
        return deaf_ok;
    }
    bool Restore() override
    {
        calls.push_back("restore");
        return true;
    }
    bool FlushInput() override
    {
        calls.push_back("flush");
        return true;
    }
    bool HoldSwitch(bool on) override
    {
        calls.push_back(on ? "hold on" : "hold off");
        return hold_ok;
    }

    std::vector<std::string> calls;
    bool save_ok = true;
    bool deaf_ok = true;
    bool hold_ok = true;
};

} // namespace

TEST_CASE("console keeper makes tty1 deaf before it flushes", "[console keeper]")
{
    FakeTerminal terminal;
    ConsoleKeeper keeper(terminal);
    CHECK(keeper.Deafen());
    CHECK(terminal.calls == std::vector<std::string>{"save", "deaf", "flush"});
}

TEST_CASE("console keeper flushes even when the mode cannot be changed", "[console keeper]")
{
    FakeTerminal terminal;
    terminal.deaf_ok = false;
    ConsoleKeeper keeper(terminal);
    CHECK_FALSE(keeper.Deafen());
    CHECK(terminal.calls.back() == "flush");
    terminal.calls.clear();
    keeper.PrepareLogin();
    CHECK(terminal.calls == std::vector<std::string>{"flush"});
}

TEST_CASE("console keeper gives the login its saved mode, then an empty input", "[console keeper]")
{
    FakeTerminal terminal;
    ConsoleKeeper keeper(terminal);
    keeper.Deafen();
    terminal.calls.clear();
    CHECK(keeper.PrepareLogin());
    CHECK(terminal.calls == std::vector<std::string>{"restore", "flush"});
}

TEST_CASE("console keeper reports the hold's failure and changes nothing else", "[console keeper]")
{
    FakeTerminal terminal;
    terminal.hold_ok = false;
    ConsoleKeeper keeper(terminal);
    CHECK_FALSE(keeper.Hold(true));
    CHECK(terminal.calls == std::vector<std::string>{"hold on"});
    CHECK_FALSE(keeper.Hold(false));
}

TEST_CASE("console keeper releases a deaf terminal once", "[console keeper]")
{
    FakeTerminal terminal;
    ConsoleKeeper keeper(terminal);
    keeper.Release();
    CHECK(terminal.calls.empty());
    keeper.Deafen();
    terminal.calls.clear();
    keeper.Release();
    keeper.Release();
    CHECK(terminal.calls == std::vector<std::string>{"restore"});
}
