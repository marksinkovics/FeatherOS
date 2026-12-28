#include <catch2/catch_test_macros.hpp>

#include "kernel/security/trace_rule.h"
#include "user/syscall_abi.h"

#include <cstdint>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

constexpr uint64_t Caller = 10;

Security::TraceSubject Subject(uint32_t user, uint64_t rights = User::RightsAll)
{
    return {Caller, user, rights};
}

Security::TraceTarget Child(uint32_t user, uint64_t rights = 0)
{
    return {20, Caller, false, user, user, user, rights};
}

} // namespace

TEST_CASE("trace: a direct child with the caller's uid and fewer rights is allowed",
          "[security][trace]")
{
    CHECK(Security::MayTrace(Subject(1000), Child(1000)) == 0);
    CHECK(Security::MayTrace(Subject(0), Child(0, User::RightsAll)) == 0);
    CHECK(Security::MayTrace(Subject(1000, User::RightIpc), Child(1000, User::RightIpc)) == 0);
}

TEST_CASE("trace: a process that is not a child needs RightSignal and must not be an ancestor",
          "[security][trace]")
{
    Security::TraceTarget stranger = Child(1000);
    stranger.parent = 99;
    CHECK(Security::MayTrace(Subject(1000), stranger) == 0);
    CHECK(Security::MayTrace(Subject(1000, User::RightIpc), stranger) ==
          User::SyscallErrorNotPermitted);
    CHECK(Security::MayTrace(Subject(1000, User::RightSignal), stranger) == 0);
    stranger.ancestor = true;
    CHECK(Security::MayTrace(Subject(1000), stranger) == User::SyscallErrorNotPermitted);

    Security::TraceTarget other_user = Child(1001);
    other_user.parent = 99;
    CHECK(Security::MayTrace(Subject(1000), other_user) == User::SyscallErrorNotPermitted);
    Security::TraceTarget stronger = Child(1000, User::RightPower);
    stronger.parent = 99;
    CHECK(Security::MayTrace(Subject(1000, User::RightSignal), stronger) ==
          User::SyscallErrorNotPermitted);
}

TEST_CASE("trace: never itself or init", "[security][trace]")
{
    Security::TraceTarget self = Child(1000);
    self.process = Caller;
    CHECK(Security::MayTrace(Subject(1000), self) == User::SyscallErrorNotChild);

    Security::TraceTarget init = Child(0);
    init.init = true;
    CHECK(Security::MayTrace(Subject(0), init) == User::SyscallErrorNotChild);
}

TEST_CASE("trace: no elevation, whichever uid the caller has", "[security][trace]")
{
    CHECK(Security::MayTrace(Subject(1000), Child(0)) == User::SyscallErrorNotPermitted);
    CHECK(Security::MayTrace(Subject(1000), Child(1001)) == User::SyscallErrorNotPermitted);
    CHECK(Security::MayTrace(Subject(0), Child(1000)) == User::SyscallErrorNotPermitted);

    // A set-uid program: real is the caller's, effective is root.
    Security::TraceTarget setuid = Child(1000);
    setuid.effective_user = 0;
    CHECK(Security::MayTrace(Subject(1000), setuid) == User::SyscallErrorNotPermitted);
    // A saved uid that could be switched to.
    Security::TraceTarget saved = Child(1000);
    saved.saved_user = 0;
    CHECK(Security::MayTrace(Subject(1000), saved) == User::SyscallErrorNotPermitted);
    // A daemon that dropped to the caller's uid with a root real uid.
    Security::TraceTarget real = Child(1000);
    real.real_user = 0;
    CHECK(Security::MayTrace(Subject(1000), real) == User::SyscallErrorNotPermitted);
}

TEST_CASE("trace: the child's rights must lie within the caller's", "[security][trace]")
{
    CHECK(Security::MayTrace(Subject(1000, User::RightIpc), Child(1000, User::RightIpc)) == 0);
    CHECK(Security::MayTrace(Subject(1000, User::RightIpc), Child(1000, User::RightPower)) ==
          User::SyscallErrorNotPermitted);
    CHECK(Security::MayTrace(Subject(1000, 0), Child(1000, User::RightIpc)) ==
          User::SyscallErrorNotPermitted);
}

TEST_CASE("trace: the ABI numbers are fixed", "[security][trace]")
{
    CHECK(static_cast<uint64_t>(User::SyscallNumber::Trace) == 98);
    CHECK(User::LastSyscallNumber == User::SyscallNumber::Trace);
    CHECK(sizeof(User::TraceBlock) == 40);
    CHECK(sizeof(User::TraceRegisters) == 272);
    CHECK(User::SpawnTraced == 256);
    CHECK(User::SignalTrap == 5);
}
