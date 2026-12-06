#include <catch2/catch_test_macros.hpp>

#include "kernel/terminal/switch_hold.h"
#include "kernel/terminal/terminal.h"
#include "support/terminal_device.h"
#include "user/syscall_abi.h"

namespace Terminals = FeatherOS::Terminals;
namespace User = FeatherOS::User;
using Terminals::SwitchHold;
using Terminals::Terminal;

TEST_CASE("T9b: the switch hold permits a console with no session or the holder's own",
          "[terminal][security]")
{
    TestTerminalDevice first_device;
    TestTerminalDevice second_device;
    TestTerminalDevice login_device;
    Terminal holders(first_device.Device());
    Terminal other(second_device.Device());
    Terminal login(login_device.Device());
    REQUIRE(holders.Acquire(10, 10));
    REQUIRE(other.Acquire(20, 20));

    SwitchHold hold;
    int holder = 0;
    REQUIRE_FALSE(hold.Held());
    REQUIRE(hold.Permits(other.Session()));

    REQUIRE(hold.Take(&holder, holders.Session()) == 0);
    REQUIRE(hold.Held());
    REQUIRE_FALSE(hold.Permits(other.Session()));
    REQUIRE(hold.Permits(holders.Session()));
    REQUIRE(hold.Permits(login.Session()));
    REQUIRE(login.Session() == 0);

    REQUIRE(hold.Release(&holder) == 0);
    REQUIRE_FALSE(hold.Held());
    REQUIRE(hold.Permits(other.Session()));
}

TEST_CASE("T9b: the switch hold has one holder and ends with it", "[terminal][security]")
{
    SwitchHold hold;
    int first = 0;
    int second = 0;
    REQUIRE(hold.Take(&first, 10) == 0);
    REQUIRE(hold.Take(&first, 10) == 0);
    REQUIRE(hold.Take(&second, 20) == User::SyscallErrorBusy);
    REQUIRE_FALSE(hold.Permits(20));
    REQUIRE(hold.Permits(10));

    REQUIRE(hold.Release(&second) == User::SyscallErrorNotPermitted);
    REQUIRE(hold.Held());
    hold.End(&second);
    REQUIRE(hold.Held());

    hold.End(&first);
    REQUIRE_FALSE(hold.Held());
    REQUIRE(hold.Permits(20));
    REQUIRE(hold.Release(&second) == 0);
    REQUIRE(hold.Take(&second, 20) == 0);
    REQUIRE_FALSE(hold.Permits(10));
}

TEST_CASE("T9b: a holder without a session permits only consoles with none", "[terminal][security]")
{
    SwitchHold hold;
    int holder = 0;
    REQUIRE(hold.Take(&holder, 0) == 0);
    REQUIRE(hold.Permits(0));
    REQUIRE_FALSE(hold.Permits(7));
}
