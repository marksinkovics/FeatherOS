#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/start_role.h"
#include "user/desktop/session/control.h"
#include "user/desktop/session/roles.h"

#include <cstring>

using namespace FeatherOS::Desktop;
namespace S = FeatherOS::Desktop::Session;

TEST_CASE("start-role: tester is Assistive and Tester together, named uitest", "[start-role]")
{
    StartRole role = {};
    REQUIRE(ParseStartRole("tester", &role));
    CHECK(role.roles == (S::RoleAssistive | S::RoleTester));
    CHECK(strcmp(role.app_id, "uitest") == 0);
}

TEST_CASE("start-role: the other names give their own role and nothing more", "[start-role]")
{
    StartRole shell = {};
    REQUIRE(ParseStartRole("shell", &shell));
    CHECK(shell.roles == S::RoleShell);
    StartRole reader = {};
    REQUIRE(ParseStartRole("assistive", &reader));
    CHECK(reader.roles == S::RoleAssistive);
    StartRole none = {};
    CHECK_FALSE(ParseStartRole("settings", &none));
    CHECK_FALSE(ParseStartRole("lock", &none));
    CHECK_FALSE(ParseStartRole("", &none));
    CHECK_FALSE(ParseStartRole("Tester", &none));
}

TEST_CASE("start-role: the grant is valid and names the started process only", "[start-role]")
{
    StartRole tester = {};
    REQUIRE(ParseStartRole("tester", &tester));
    constexpr uint64_t Child = (uint64_t{3} << 32) | 4001;
    const S::Grant grant = StartGrant(Child, tester);
    CHECK(S::ValidGrant(grant));
    CHECK(S::ProcessOf(grant.process_low, grant.process_high) == Child);
    CHECK((grant.flags & S::GrantByUser) != 0);

    S::RoleTable table;
    REQUIRE(table.Grant(grant));
    CHECK(table.Of(Child) == (S::RoleAssistive | S::RoleTester));
    CHECK(table.Of(4001) == 0);
    CHECK(table.Of(4002) == 0);
    CHECK(table.Of(Child + 1) == 0);
    CHECK(strcmp(table.AppOf(Child), "uitest") == 0);
    CHECK(table.AppOf(4002) == nullptr);

    // The id comes back for another program once the child is gone and its grant revoked.
    table.Revoke(Child);
    CHECK(table.Of(Child) == 0);
    CHECK(table.AppOf(Child) == nullptr);

    StartRole reader = {};
    REQUIRE(ParseStartRole("assistive", &reader));
    S::RoleTable other;
    REQUIRE(other.Grant(StartGrant(4002, reader)));
    CHECK((other.Of(4002) & S::RoleTester) == 0);
}
