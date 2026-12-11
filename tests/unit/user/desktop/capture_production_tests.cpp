#include "user/desktop/compositor/capture_policy.h"
#include "user/desktop/compositor/time_policy.h"
#include "user/desktop/session/control.h"

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS::Desktop;

TEST_CASE("capture.production: only a launch by the user with the Capture role", "[desktop]")
{
    CHECK(CapturePermitted(Session::RoleCapture, true));
    CHECK_FALSE(CapturePermitted(Session::RoleCapture, false));
    CHECK_FALSE(CapturePermitted(Session::RoleTester, true));
    CHECK_FALSE(CapturePermitted(Session::RoleTester | Session::RoleCapture, false));
    CHECK(CaptureRated(Session::RoleTester | Session::RoleCapture));
    CHECK(ShowFolderPermitted(Session::RoleCapture));
    CHECK_FALSE(ShowFolderPermitted(Session::RoleTester));
    CHECK_FALSE(ShowFolderPermitted(0));
    CHECK((Session::GrantableRoles & Session::RoleCapture) != 0);
    CHECK((Session::GrantableRoles & Session::RoleTester) == 0);
    CHECK((Session::RolesNeedingService & Session::RoleCapture) == 0);
}

TEST_CASE("inject.production: no role may inject (T14)", "[desktop]")
{
    using FeatherOS::Desktop::Wire::Opcode;
    for (const uint32_t roles : {uint32_t{0}, Session::RoleTester, ~uint32_t{0}})
    {
        CHECK_FALSE(InjectPermitted(Opcode::InjectKey, roles));
        CHECK_FALSE(InjectPermitted(Opcode::InjectPointer, roles));
    }
}
