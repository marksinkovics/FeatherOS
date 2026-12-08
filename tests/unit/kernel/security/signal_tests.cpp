#include <catch2/catch_test_macros.hpp>

#include "kernel/security/signal_rule.h"
#include "user/syscall_abi.h"

#include <cstdint>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

constexpr int Term = User::SignalTerminate;
constexpr uint64_t NoRights = 0;

Security::SignalSender Sender(uint32_t user, uint64_t rights = NoRights)
{
    return {10, user, rights, 5, 3};
}

Security::SignalTarget Target(uint32_t owner, uint64_t group = 6, uint64_t session = 4)
{
    return {20, false, owner, group, session};
}

} // namespace

TEST_CASE("signal T7: init is never signalled, not even by uid 0 with the right",
          "[security][signal]")
{
    Security::SignalTarget init = Target(0, 5);
    init.init = true;
    CHECK_FALSE(Security::MaySignal(Sender(0, User::RightSignal), init, true, Term));
    CHECK_FALSE(
        Security::MaySignal(Sender(0, User::RightSignal), init, true, User::SignalContinue));
}

TEST_CASE("signal T7: oneself is always allowed", "[security][signal]")
{
    Security::SignalTarget self = Target(99, 1, 1);
    self.process = 10;
    CHECK(Security::MaySignal(Sender(1000), self, false, Term));
}

TEST_CASE("signal T7: a descendant or a group member of the same owner is reached",
          "[security][signal]")
{
    CHECK(Security::MaySignal(Sender(1000), Target(1000), true, Term));
    CHECK(Security::MaySignal(Sender(1000), Target(1000, 5), false, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(1000), false, Term));
}

TEST_CASE("signal T7: the Signal right reaches an unrelated process of the same owner only",
          "[security][signal]")
{
    CHECK(Security::MaySignal(Sender(1000, User::RightSignal), Target(1000), false, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000, User::RightSignal), Target(1001), false, Term));
}

TEST_CASE("signal T7: a group member or a descendant of another owner is refused",
          "[security][signal]")
{
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(1001, 5), false, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(1001), true, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(0, 5), false, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000, User::RightSignal), Target(0, 5), true, Term));
}

TEST_CASE("signal T7: uid 0 reaches any owner, but still by descent, group or the right",
          "[security][signal]")
{
    CHECK(Security::MaySignal(Sender(0), Target(1000), true, Term));
    CHECK(Security::MaySignal(Sender(0), Target(1000, 5), false, Term));
    CHECK(Security::MaySignal(Sender(0, User::RightSignal), Target(1000), false, Term));
    CHECK_FALSE(Security::MaySignal(Sender(0), Target(1000), false, Term));
}

TEST_CASE("signal T7: the owner is 0 while any of the three uids is 0, else the effective uid",
          "[security][signal]")
{
    CHECK(Security::Owner(1000, 1000, 1000) == 1000);
    CHECK(Security::Owner(1000, 0, 0) == 0);
    CHECK(Security::Owner(0, 1000, 1000) == 0);
    CHECK(Security::Owner(1000, 1000, 0) == 0);
    CHECK(Security::Owner(1000, 1001, 1002) == 1001);
}

TEST_CASE("signal T7: a setuid child is signalled as uid 0, also after seteuid(getuid())",
          "[security][signal]")
{
    const uint32_t running = Security::Owner(1000, 0, 0);
    const uint32_t dropped = Security::Owner(1000, 1000, 0);
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(running, 5), true, Term));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(dropped, 5), true, Term));
}

TEST_CASE("signal T7: a uid 0 process after seteuid(1000) is not signalled by 1000",
          "[security][signal]")
{
    const uint32_t owner = Security::Owner(0, 1000, 0);
    CHECK(owner == 0);
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(owner, 5), true, Term));
}

TEST_CASE("signal T7: a daemon with real and saved uid 1000 and effective 1001 is owned by 1001",
          "[security][signal]")
{
    const uint32_t owner = Security::Owner(1000, 1001, 1002);
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(owner, 5), true, Term));
    CHECK(Security::MaySignal(Sender(1001), Target(owner, 5), true, Term));
}

TEST_CASE("signal T7: SIGCONT reaches a process of the sender's session, any owner",
          "[security][signal]")
{
    CHECK(Security::MaySignal(Sender(1000), Target(0, 6, 3), false, User::SignalContinue));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(0, 6, 4), false, User::SignalContinue));
    CHECK_FALSE(Security::MaySignal(Sender(1000), Target(0, 6, 3), false, Term));
}
