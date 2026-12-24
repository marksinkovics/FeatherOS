#include <catch2/catch_test_macros.hpp>

#include "user/auth/elevate.h"

#include <cerrno>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::User::Auth;
namespace User = FeatherOS::User;

const std::string PasswdText = "root:x:0:0:System administrator:/:/system/shell\n"
                               "feather:x:1000:1000:Feather User:/home/feather:/system/shell\n"
                               "primary:x:1001:100::/home/primary:\n"
                               "plain:x:1002:1002::/home/plain:\n"
                               "nopass:x:1003:1003::/home/nopass:\n"
                               "locked:x:1004:1004::/home/locked:\n"
                               "orphan:x:1005:1005::/home/orphan:\n";
const std::string GroupText = "root:x:0:\nadmin:x:100:feather,nopass,locked,orphan\n";
const std::string SomeHash = "$fp1$1000$" + std::string(32, 'a') + "$" + std::string(64, 'b');
const std::string ShadowText = "root:*\nfeather:" + SomeHash + "\nprimary:" + SomeHash +
                               "\nplain:" + SomeHash + "\nnopass:\nlocked:*\n";

AccountFile Whole(const std::string& text)
{
    return {text.data(), text.size(), true};
}

Permit May(uint32_t uid)
{
    PasswdEntry caller;
    return MaySudo(Whole(PasswdText), Whole(ShadowText), Whole(GroupText), uid, &caller);
}

bool Parse(std::vector<const char*> argv, SudoArguments* arguments)
{
    argv.insert(argv.begin(), "sudo");
    return ParseSudoArguments(static_cast<int>(argv.size()), argv.data(), arguments);
}

} // namespace

TEST_CASE("sudo lets only administrators with a login in", "[auth][elevate]")
{
    CHECK(May(0) == Permit::Free);
    CHECK(May(1000) == Permit::Password);
    CHECK(May(1001) == Permit::Password);
    CHECK(May(1002) == Permit::NotAdministrator);
    CHECK(May(1003) == Permit::Free);
    CHECK(May(1004) == Permit::NoLogin);
    CHECK(May(1005) == Permit::NoLogin);
    CHECK(May(4000) == Permit::NoUser);
}

TEST_CASE("sudo refuses account files it did not read whole, but not for uid 0", "[auth][elevate]")
{
    const AccountFile missing{"", 0, false};
    PasswdEntry caller;
    CHECK(MaySudo(missing, Whole(ShadowText), Whole(GroupText), 1000, &caller) ==
          Permit::Unreadable);
    CHECK(MaySudo(Whole(PasswdText), missing, Whole(GroupText), 1000, &caller) ==
          Permit::Unreadable);
    CHECK(MaySudo(Whole(PasswdText), Whole(ShadowText), missing, 1000, &caller) ==
          Permit::Unreadable);
    CHECK(MaySudo(missing, missing, missing, 0, &caller) == Permit::Free);
    CHECK(std::string(caller.name) == "root");
}

TEST_CASE("sudo's arguments end at the command", "[auth][elevate]")
{
    SudoArguments arguments{};
    REQUIRE(Parse({"ls", "-S", "-u", "x"}, &arguments));
    CHECK_FALSE(arguments.from_input);
    CHECK(arguments.user == nullptr);
    CHECK(arguments.command == 1);
    REQUIRE(Parse({"-S", "-u", "feather", "id"}, &arguments));
    CHECK(arguments.from_input);
    CHECK(std::string(arguments.user) == "feather");
    CHECK(arguments.command == 4);
    REQUIRE(Parse({"--", "-odd"}, &arguments));
    CHECK(arguments.command == 2);

    CHECK_FALSE(Parse({}, &arguments));
    CHECK_FALSE(Parse({"-S"}, &arguments));
    CHECK_FALSE(Parse({"--"}, &arguments));
    CHECK_FALSE(Parse({"-u"}, &arguments));
    CHECK_FALSE(Parse({"-u", "feather"}, &arguments));
    CHECK_FALSE(Parse({"-S", "-S", "id"}, &arguments));
    CHECK_FALSE(Parse({"-u", "a", "-u", "b", "id"}, &arguments));
    CHECK_FALSE(Parse({"-i", "id"}, &arguments));
    CHECK_FALSE(Parse({""}, &arguments));
}

TEST_CASE("sudo and su give no right the caller's base lacks, but to root", "[auth][elevate]")
{
    const uint64_t all = User::RightsAll;
    CHECK(CommandRights(0, all, 0) == all);
    CHECK(CommandRights(1000, all, all) == SessionRights);
    const uint64_t no_seat = SessionRights & ~static_cast<uint64_t>(User::RightSeat);
    CHECK(CommandRights(1000, all, no_seat) == no_seat);
    CHECK(ShellRights(all, no_seat) == no_seat);
    // Never more than the program holds, which the kernel would refuse.
    CHECK(ShellRights(User::RightSignal, all) == User::RightSignal);
    CHECK((SessionRights & (User::RightIdentity | User::RightMount | User::RightService)) == 0);
    CHECK((SessionRights & User::RightPages) == 0);
    CHECK(SessionRights == 0x1b66);
}

TEST_CASE("the command's environment is fixed", "[auth][elevate]")
{
    PasswdEntry target;
    REQUIRE(FindPasswdByName(PasswdText.data(), PasswdText.size(), "feather", &target));
    Environment environment;
    REQUIRE(FixedEnvironment(target, "plain", &environment));
    std::vector<std::string> lines;
    for (char** variable = environment.variables; *variable != nullptr; ++variable)
    {
        lines.emplace_back(*variable);
    }
    CHECK(lines == std::vector<std::string>{"PATH=/bin:/sbin:/system", "HOME=/home/feather",
                                            "USER=feather", "LOGNAME=feather",
                                            "SHELL=/system/shell", "SUDO_USER=plain"});

    REQUIRE(FindPasswdByName(PasswdText.data(), PasswdText.size(), "plain", &target));
    REQUIRE(FixedEnvironment(target, nullptr, &environment));
    CHECK(std::string(environment.variables[4]) == "SHELL=shell");
    CHECK(environment.variables[5] == nullptr);
}

TEST_CASE("a line of the command's environment is never cut", "[auth][elevate]")
{
    PasswdEntry target;
    REQUIRE(FindPasswdByName(PasswdText.data(), PasswdText.size(), "feather", &target));
    Environment environment;
    const std::string fits(EnvironmentLineSize - sizeof("SUDO_USER="), 'a');
    REQUIRE(FixedEnvironment(target, fits.c_str(), &environment));
    CHECK(std::string(environment.variables[5]) == "SUDO_USER=" + fits);
    CHECK_FALSE(FixedEnvironment(target, (fits + 'a').c_str(), &environment));
}

TEST_CASE("only an account with a password has one to be asked for", "[auth][elevate]")
{
    CHECK(LoginOf(Whole(ShadowText), "feather") == Login::Password);
    CHECK(LoginOf(Whole(ShadowText), "nopass") == Login::None);
    CHECK(LoginOf(Whole(ShadowText), "locked") == Login::None);
    CHECK(LoginOf(Whole(ShadowText), "orphan") == Login::None);
    CHECK(LoginOf({"", 0, false}, "feather") == Login::Unreadable);
}

TEST_CASE("su tries / only when its home may be at fault", "[auth][elevate]")
{
    CHECK(RetryInRoot(ENOENT, "/home/x"));
    CHECK(RetryInRoot(EACCES, "/home/x"));
    CHECK(RetryInRoot(ENOTDIR, "/home/x"));
    CHECK_FALSE(RetryInRoot(ENOMEM, "/home/x"));
    CHECK_FALSE(RetryInRoot(EPERM, "/home/x"));
    CHECK_FALSE(RetryInRoot(ENOENT, "/"));
}
