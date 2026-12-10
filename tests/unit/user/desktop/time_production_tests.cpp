// Built without FEATHEROS_TEST_BUILD by its own target (tests/unit/CMakeLists.txt).

#include "user/desktop/compositor/start_role.h"
#include "user/desktop/compositor/time_policy.h"
#include "user/desktop/session/control.h"

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS::Desktop;

#if FEATHEROS_TEST_BUILD
#error "this target is the production half: it must not define FEATHEROS_TEST_BUILD"
#endif

TEST_CASE("time.production: Wait and Advance are refused whatever the roles", "[time][production]")
{
    CHECK_FALSE(TimeEnabled());
    const uint32_t every = Session::RoleShell | Session::RoleAssistive | Session::RoleSettings |
                           Session::RoleLock | Session::RoleTasks | Session::RoleTester;
    for (const uint32_t roles : {uint32_t{0}, Session::RoleTester, every})
    {
        CHECK_FALSE(TimeRequestPermitted(Wire::Opcode::Wait, roles));
        CHECK_FALSE(TimeRequestPermitted(Wire::Opcode::Advance, roles));
    }
    CHECK((Session::GrantableRoles & Session::RoleTester) == 0);
    CHECK((Session::RolesNeedingService & Session::RoleTester) == 0);
}

TEST_CASE("time.production: --start-role has no tester", "[time][production]")
{
    StartRole role = {};
    CHECK_FALSE(ParseStartRole("tester", &role));
    CHECK(ParseStartRole("assistive", &role));
    CHECK(role.roles == Session::RoleAssistive);
}
