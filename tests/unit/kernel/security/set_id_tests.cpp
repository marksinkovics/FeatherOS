#include <catch2/catch_test_macros.hpp>

#include "kernel/process_arguments.h"
#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/security/view.h"
#include "user/syscall_abi.h"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

using Security::Snapshot;

constexpr uint64_t All = User::RightsAll;
constexpr uint64_t NoIdentity = User::RightsAll & ~User::RightIdentity;
constexpr uint64_t Basic = User::RightSignal | User::RightNetClient;

Snapshot Make(std::array<uint32_t, 3> users, std::array<uint32_t, 3> groups, uint64_t permitted,
              uint64_t base, uint32_t group_count = 2)
{
    Security::Fields fields{};
    fields.real_user = users[0];
    fields.user = users[1];
    fields.saved_user = users[2];
    fields.real_group = groups[0];
    fields.group = groups[1];
    fields.saved_group = groups[2];
    fields.group_count = group_count;
    fields.groups[0] = 7;
    fields.groups[1] = 8;
    fields.permitted = permitted;
    fields.base = base;
    const Security::Credentials* credentials = Security::Create(fields);
    REQUIRE(credentials != nullptr);
    return Snapshot(credentials);
}

struct Case
{
    const char* name;
    std::array<uint32_t, 3> start;
    uint64_t permitted;
    uint32_t id;
    bool allowed;
    std::array<uint32_t, 3> after;
    uint32_t groups_after;
};

// POSIX: with appropriate privileges (effective uid 0, and Identity here) setuid sets all three;
// without, only the effective id, and only to the real or the saved one.
const Case UserCases[] = {
    {"root drops for good", {0, 0, 0}, All, 1000, true, {1000, 1000, 1000}, 0},
    {"root setuid(0) changes nothing", {0, 0, 0}, All, 0, true, {0, 0, 0}, 2},
    {"root without Identity cannot become another user", {0, 0, 0}, NoIdentity, 1000, false, {}, 0},
    {"root without Identity may setuid(0)", {0, 0, 0}, NoIdentity, 0, true, {0, 0, 0}, 2},
    {"a set-id root program (real 1000) sets all three", {1000, 0, 0}, All, 1000, true,
     {1000, 1000, 1000}, 2},
    {"a set-id root program may become a third user", {1000, 0, 0}, All, 500, true, {500, 500, 500},
     0},
    {"a user with a saved 0 takes only its effective id", {1000, 1000, 0}, Basic, 0, true,
     {1000, 0, 0}, 2},
    {"a user takes its real uid back and keeps the saved one", {1000, 0, 0}, NoIdentity, 1000, true,
     {1000, 1000, 0}, 2},
    {"the same with the effective uid 0 but no Identity", {1000, 0, 5}, NoIdentity, 5, true,
     {1000, 5, 5}, 2},
    {"a user cannot become another user", {1000, 1000, 1000}, Basic, 1001, false, {}, 0},
    {"a user with a saved uid cannot reach a third", {1000, 1000, 2000}, Basic, 3000, false, {}, 0},
    {"effective 1000 of a real 0 may go back to 0 by its saved uid", {0, 1000, 0}, All, 0, true,
     {0, 0, 0}, 2},
    {"a real 0 whose effective uid is 1000 sets only the effective one", {0, 1000, 0}, All, 1000,
     true, {0, 1000, 0}, 2},
};

struct GroupCase
{
    const char* name;
    std::array<uint32_t, 3> users;
    uint64_t permitted;
    std::array<uint32_t, 3> start;
    uint32_t id;
    bool allowed;
    std::array<uint32_t, 3> after;
};

const GroupCase GroupCases[] = {
    {"root sets all three", {0, 0, 0}, All, {0, 0, 0}, 100, true, {100, 100, 100}},
    {"root without Identity cannot", {0, 0, 0}, NoIdentity, {0, 0, 0}, 100, false, {}},
    {"a set-id root program sets all three", {1000, 0, 0}, All, {100, 100, 100}, 500, true,
     {500, 500, 500}},
    {"a user takes its saved gid as the effective one only", {1000, 1000, 1000}, Basic,
     {100, 100, 200}, 200, true, {100, 200, 200}},
    {"a user takes its real gid back and keeps the saved one", {1000, 1000, 1000}, Basic,
     {100, 200, 300}, 100, true, {100, 100, 300}},
    {"a user cannot take a third gid", {1000, 1000, 1000}, Basic, {100, 100, 200}, 300, false, {}},
    {"effective uid 0 counts, not the real one", {0, 1000, 0}, Basic, {100, 100, 100}, 500, false,
     {}},
};

} // namespace

TEST_CASE("set id: setuid decides on one snapshot as POSIX has it", "[security][derive][setid]")
{
    for (const Case& row : UserCases)
    {
        INFO(row.name);
        const Snapshot start = Make(row.start, {100, 100, 100}, row.permitted, row.permitted);
        const Security::Derived derived = Security::SetUserId(*start, row.id);
        const Snapshot after(derived.credentials);
        if (!row.allowed)
        {
            CHECK(after.Get() == nullptr);
            CHECK(derived.error == User::SyscallErrorNotPermitted);
            continue;
        }
        REQUIRE(after);
        CHECK(after->real_user == row.after[0]);
        CHECK(after->user == row.after[1]);
        CHECK(after->saved_user == row.after[2]);
        CHECK(after->group_count == row.groups_after);
        CHECK(after->real_group == 100);
    }
}

TEST_CASE("set id: setgid decides on one snapshot as POSIX has it", "[security][derive][setid]")
{
    for (const GroupCase& row : GroupCases)
    {
        INFO(row.name);
        const Snapshot start = Make(row.users, row.start, row.permitted, row.permitted);
        const Security::Derived derived = Security::SetGroupId(*start, row.id);
        const Snapshot after(derived.credentials);
        if (!row.allowed)
        {
            CHECK(after.Get() == nullptr);
            CHECK(derived.error == User::SyscallErrorNotPermitted);
            continue;
        }
        REQUIRE(after);
        CHECK(after->real_group == row.after[0]);
        CHECK(after->group == row.after[1]);
        CHECK(after->saved_group == row.after[2]);
        CHECK(after->group_count == 2);
        CHECK(after->user == row.users[1]);
    }
}

TEST_CASE("set id: setuid never gives more than the same snapshot's setresuid would",
          "[security][derive][setid]")
{
    // Whatever the state, setuid's result is one the kernel's own rule allows for the same ids.
    const std::array<uint32_t, 4> values = {0, 5, 1000, 2000};
    for (const uint32_t real : values)
    {
        for (const uint32_t effective : values)
        {
            for (const uint32_t saved : values)
            {
                for (const uint64_t permitted : {All, NoIdentity, Basic})
                {
                    const Snapshot start = Make({real, effective, saved}, {1, 1, 1}, permitted, All);
                    for (const uint32_t id : values)
                    {
                        const Snapshot set(Security::SetUserId(*start, id).credentials);
                        if (!set)
                        {
                            continue;
                        }
                        const Snapshot general(Security::ChangeUserIds(*start, set->real_user,
                                                                       set->user, set->saved_user)
                                                   .credentials);
                        CHECK(general);
                        CHECK(set->user == id);
                        // Without all-ids privilege the real and the saved ids stay.
                        if (!(effective == 0 && (permitted & User::RightIdentity) != 0))
                        {
                            CHECK(set->real_user == real);
                            CHECK(set->saved_user == saved);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("credentials: the live count returns once the objects are released",
          "[security][credentials]")
{
    const uint64_t before = Security::LiveCount();
    Security::Fields fields{};
    fields.user = 5;
    const Security::Credentials* first = Security::Create(fields);
    const Security::Credentials* second = Security::Create(fields);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(Security::LiveCount() == before + 2);
    Security::Acquire(first);
    Security::Release(first);
    CHECK(Security::LiveCount() == before + 2);
    Security::Release(first);
    CHECK(Security::LiveCount() == before + 1);
    {
        Security::Slot slot(second);
        const Snapshot taken = slot.Take();
        const Security::Credentials* gone = slot.Detach();
        CHECK(Security::LiveCount() == before + 1);
        Security::Release(gone);
        CHECK(Security::LiveCount() == before + 1);
    }
    CHECK(Security::LiveCount() == before);
    // The kernel's own object and a share of it are not counted.
    const Security::Derived shared =
        Security::Restrict(Security::Kernel, User::RightsAll);
    CHECK(Security::LiveCount() == before);
    Security::Release(shared.credentials);
    // Setting the ids a process has returns its own object.
    CHECK(Security::SetUserId(Security::Kernel, 0).credentials == &Security::Kernel);
    CHECK(Security::LiveCount() == before);
    const Snapshot changed(Security::SetUserId(Security::Kernel, 1000).credentials);
    CHECK(Security::LiveCount() == before + 1);
}

TEST_CASE("set id: the arguments page flag follows the credentials' set-id flag",
          "[security][credentials]")
{
    CHECK(FeatherOS::Process::ProgramFlags(0) == 0);
    CHECK(FeatherOS::Process::ProgramFlags(User::CredentialConfined) == 0);
    CHECK(FeatherOS::Process::ProgramFlags(User::CredentialSetId) == User::ProgramSetId);
    CHECK(FeatherOS::Process::ProgramFlags(User::CredentialSetId | User::CredentialConfined) ==
          User::ProgramSetId);
}

TEST_CASE("credentials: InGroup knows the effective group and the supplementary ones only",
          "[security][credentials]")
{
    const Snapshot snapshot = Make({1000, 1000, 1000}, {100, 100, 100}, All, All, 0);
    CHECK(Security::InGroup(*snapshot, 100));
    CHECK_FALSE(Security::InGroup(*snapshot, 200));
    Security::Fields fields = Security::FieldsOf(*snapshot);
    fields.groups[0] = 200;
    fields.groups[1] = 300;
    fields.groups[2] = 400;
    fields.group_count = 2;
    const Snapshot with_groups(Security::Create(fields));
    CHECK(Security::InGroup(*with_groups, 100));
    CHECK(Security::InGroup(*with_groups, 200));
    CHECK(Security::InGroup(*with_groups, 300));
    // Past group_count a stale slot does not count.
    CHECK_FALSE(Security::InGroup(*with_groups, 400));
    CHECK(Security::InGroup(Security::Kernel, 0));
    CHECK_FALSE(Security::InGroup(Security::Kernel, 1));
}

namespace
{

constexpr uint64_t Elevate = User::RightElevate;
constexpr uint64_t Unprivileged = Basic | Elevate;
constexpr uint32_t Regular = User::ModeRegular;

Snapshot Own(const Security::Credentials& credentials)
{
    return Snapshot(Security::Acquire(&credentials));
}

Snapshot Program(const Security::SetIdResult& result)
{
    REQUIRE(result.derived.credentials != nullptr);
    CHECK(result.derived.error == 0);
    return Snapshot(result.derived.credentials);
}

Security::ProgramNode Node(uint32_t permissions, uint32_t owner = 0, uint32_t group = 0)
{
    return {Regular | permissions, owner, group, true};
}

} // namespace

TEST_CASE("set id T1: each condition of BitsCount alone", "[security][derive][setid]")
{
    const Snapshot caller = Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
    const Security::ProgramNode setuid = Node(04755);
    CHECK(Security::BitsCount(*caller, setuid, false));
    CHECK(Security::BitsCount(*caller, Node(02755), false));
    CHECK(Security::BitsCount(*caller, Node(06755), false));

    SECTION("the node")
    {
        CHECK_FALSE(Security::BitsCount(*caller, {User::ModeDirectory | 04755, 0, 0, true}, false));
        CHECK_FALSE(
            Security::BitsCount(*caller, {User::ModeSymbolicLink | 04755, 0, 0, true}, false));
        CHECK_FALSE(Security::BitsCount(*caller, {04755, 0, 0, true}, false));
        CHECK_FALSE(Security::BitsCount(*caller, {Regular | 04755, 0, 0, false}, false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(0755), false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(01755), false));
    }
    SECTION("an execute bit goes with each set-id bit")
    {
        CHECK_FALSE(Security::BitsCount(*caller, Node(04644), false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(04055), false));
        CHECK(Security::BitsCount(*caller, Node(04100), false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(02705), false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(02645), false));
        CHECK(Security::BitsCount(*caller, Node(02010), false));
        // 02000 without 0010 is not rescued by the owner's bit, nor 04000 by the group's.
        CHECK_FALSE(Security::BitsCount(*caller, Node(02700), false));
        CHECK_FALSE(Security::BitsCount(*caller, Node(04010), false));
    }
    SECTION("the caller")
    {
        const Snapshot without = Make({1000, 1000, 1000}, {100, 100, 100}, Basic, Basic);
        CHECK_FALSE(Security::BitsCount(*without, setuid, false));
        // Elevate in base alone is not enough while the effective uid is not 0.
        const Snapshot base_only = Make({1000, 1000, 1000}, {100, 100, 100}, Basic, Unprivileged);
        CHECK_FALSE(Security::BitsCount(*base_only, setuid, false));
        Security::Fields fields = Security::FieldsOf(*caller);
        const Security::ViewPath entry{"/tmp", 4, User::ViewRead};
        const Security::View* view = Security::MakeView(&entry, 1);
        REQUIRE(view != nullptr);
        fields.view = view;
        const Snapshot confined(Security::Create(fields));
        Security::Release(view);
        REQUIRE(confined);
        CHECK_FALSE(Security::BitsCount(*confined, setuid, false));
        CHECK_FALSE(Security::BitsCount(*caller, setuid, true));
        const Snapshot root = Own(Security::Kernel);
        CHECK(Security::BitsCount(*root, setuid, false));
    }
}

TEST_CASE("set id T1: WithBits tables", "[security][derive][setid]")
{
    SECTION("a user becoming 0 gets every right, base keeps the caller's")
    {
        const Snapshot caller =
            Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Security::SetIdResult result = Security::WithBits(*caller, Node(04755), false);
        CHECK(result.reset);
        const Snapshot child = Program(result);
        CHECK(child->real_user == 1000);
        CHECK(child->user == 0);
        CHECK(child->saved_user == 0);
        CHECK(child->group == 100);
        CHECK(child->group_count == 2);
        CHECK(child->groups[0] == 7);
        CHECK(child->permitted == All);
        CHECK(child->base == Unprivileged);
        CHECK(child->rights == All);
        CHECK((child->flags & User::CredentialSetId) != 0);
        // The caller's object is untouched.
        CHECK(caller->user == 1000);
        CHECK((caller->flags & User::CredentialSetId) == 0);
    }
    SECTION("already effective 0 with a real user: rights as they were")
    {
        const Snapshot caller = Make({1000, 0, 0}, {100, 100, 100}, Unprivileged, Basic);
        const Security::SetIdResult result = Security::WithBits(*caller, Node(04755), false);
        CHECK(result.reset);
        const Snapshot child = Program(result);
        CHECK(child->user == 0);
        CHECK(child->real_user == 1000);
        CHECK(child->permitted == Unprivileged);
        CHECK(child->base == Basic);
        CHECK((child->flags & User::CredentialSetId) != 0);
    }
    SECTION("already 0 with a real 0: nothing changes, nothing resets")
    {
        const Snapshot caller = Make({0, 0, 0}, {0, 0, 0}, Unprivileged, Basic);
        const Security::SetIdResult result = Security::WithBits(*caller, Node(04755), false);
        CHECK_FALSE(result.reset);
        const Snapshot child = Program(result);
        CHECK(child.Get() == caller.Get());
        CHECK((child->flags & User::CredentialSetId) == 0);
    }
    SECTION("1000 to 1001 keeps the rights and sets the flag")
    {
        const Snapshot caller =
            Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Security::SetIdResult result =
            Security::WithBits(*caller, Node(04755, 1001), false);
        CHECK(result.reset);
        const Snapshot child = Program(result);
        CHECK(child->real_user == 1000);
        CHECK(child->user == 1001);
        CHECK(child->saved_user == 1001);
        CHECK(child->permitted == Unprivileged);
        CHECK(child->base == Unprivileged);
        CHECK(child->rights == Unprivileged);
        CHECK((child->flags & User::CredentialSetId) != 0);
    }
    SECTION("the group follows 02000 with 0010 and leaves the uids alone")
    {
        const Snapshot caller =
            Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Security::SetIdResult with = Security::WithBits(*caller, Node(02755, 0, 50), false);
        CHECK(with.reset);
        const Snapshot child = Program(with);
        CHECK(child->user == 1000);
        CHECK(child->real_group == 100);
        CHECK(child->group == 50);
        CHECK(child->saved_group == 50);
        CHECK(child->permitted == Unprivileged);
        CHECK((child->flags & User::CredentialSetId) != 0);

        const Security::SetIdResult without =
            Security::WithBits(*caller, Node(02705, 0, 50), false);
        CHECK_FALSE(without.reset);
        CHECK(Program(without).Get() == caller.Get());
    }
    SECTION("both bits")
    {
        const Snapshot caller =
            Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Snapshot child = Program(Security::WithBits(*caller, Node(06755, 0, 50), false));
        CHECK(child->user == 0);
        CHECK(child->group == 50);
        CHECK(child->permitted == All);
    }
    SECTION("a program that does not count is the caller's object")
    {
        const Snapshot caller = Make({1000, 1000, 1000}, {100, 100, 100}, Basic, Basic);
        const Security::SetIdResult result = Security::WithBits(*caller, Node(04755), false);
        CHECK_FALSE(result.reset);
        CHECK(Program(result).Get() == caller.Get());
    }
    SECTION("no uid left that is 0: permitted is cut to base")
    {
        const Snapshot caller = Make({1000, 1000, 0}, {100, 100, 100},
                                     Unprivileged | User::RightService, Unprivileged);
        const Snapshot child = Program(Security::WithBits(*caller, Node(04755, 1001), false));
        CHECK(child->saved_user == 1001);
        CHECK(child->permitted == Unprivileged);
        CHECK(child->rights == Unprivileged);
    }
}

TEST_CASE("set id T1: the reset follows the difference of real and effective ids",
          "[security][derive][setid]")
{
    SECTION("changed ids with no difference after: no reset")
    {
        const Snapshot caller = Make({1000, 0, 0}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Security::SetIdResult result =
            Security::WithBits(*caller, Node(04755, 1000), false);
        CHECK_FALSE(result.reset);
        const Snapshot child = Program(result);
        CHECK(child->user == 1000);
        CHECK(child->saved_user == 1000);
        CHECK((child->flags & User::CredentialSetId) == 0);
    }
    SECTION("a set-id caller starting another set-id program changes nothing and still resets")
    {
        const Snapshot first =
            Program(Security::WithBits(*Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged,
                                             Unprivileged),
                                       Node(04755), false));
        const Security::SetIdResult result = Security::WithBits(*first, Node(04755), false);
        CHECK(result.reset);
        CHECK(Program(result).Get() == first.Get());
    }
    SECTION("a program the bits do not count for resets nothing, whoever starts it")
    {
        const Snapshot caller = Make({1000, 0, 0}, {100, 100, 100}, Unprivileged, Unprivileged);
        const Security::SetIdResult result = Security::WithBits(*caller, Node(0755), false);
        CHECK_FALSE(result.reset);
        CHECK(Program(result).Get() == caller.Get());
    }
    SECTION("root starting a root-owned program resets nothing")
    {
        const Snapshot root = Own(Security::Kernel);
        const Security::SetIdResult result = Security::WithBits(*root, Node(04755), false);
        CHECK_FALSE(result.reset);
        CHECK(Program(result).Get() == &Security::Kernel);
    }
    SECTION("root starting a program owned by another user drops its effective uid and resets")
    {
        const Snapshot root = Own(Security::Kernel);
        const Security::SetIdResult result =
            Security::WithBits(*root, Node(04755, 1000), false);
        CHECK(result.reset);
        const Snapshot child = Program(result);
        CHECK(child->real_user == 0);
        CHECK(child->user == 1000);
        CHECK((child->flags & User::CredentialSetId) != 0);
    }
    SECTION("a group difference alone resets")
    {
        const Snapshot caller = Make({0, 0, 0}, {100, 100, 100}, All, All);
        const Security::SetIdResult result =
            Security::WithBits(*caller, Node(02755, 0, 50), false);
        CHECK(result.reset);
    }
}

TEST_CASE("set id T1: the flag survives every change but a new identity",
          "[security][derive][setid]")
{
    const Snapshot caller = Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
    const Snapshot child = Program(Security::WithBits(*caller, Node(04755), false));
    REQUIRE((child->flags & User::CredentialSetId) != 0);
    const auto flagged = [](const Security::Derived& derived)
    {
        REQUIRE(derived.credentials != nullptr);
        const Snapshot result(derived.credentials);
        return (result->flags & User::CredentialSetId) != 0;
    };
    CHECK(flagged(Security::ChangeUserIds(*child, User::KeepId, 1000, User::KeepId)));
    CHECK(flagged(Security::ChangeUserIds(*child, 1000, 1000, 1000)));
    CHECK(flagged(Security::ChangeGroupIds(*child, User::KeepId, 100, User::KeepId)));
    CHECK(flagged(Security::SetUserId(*child, 1000)));
    CHECK(flagged(Security::SetGroupId(*child, 100)));
    CHECK(flagged(Security::Restrict(*child, Basic)));
    CHECK(flagged(Security::DeriveForSpawn(*child)));
    CHECK(flagged(Security::DeriveForChild(*child, nullptr)));

    Security::SpawnChoice rights;
    rights.set_rights = true;
    rights.rights = Basic;
    CHECK(flagged(Security::Derive(*child, rights)));

    Security::SpawnChoice fresh;
    fresh.set_identity = true;
    fresh.user = 2000;
    fresh.group = 2000;
    CHECK_FALSE(flagged(Security::Derive(*child, fresh)));
}

TEST_CASE("set id T1: rights cut after seteuid(getuid()) stay cut", "[security][derive][setid]")
{
    const Snapshot caller = Make({1000, 1000, 1000}, {100, 100, 100}, Unprivileged, Unprivileged);
    const Snapshot started = Program(Security::WithBits(*caller, Node(04755), false));
    REQUIRE(started->rights == All);

    const Snapshot dropped(
        Security::ChangeUserIds(*started, User::KeepId, 1000, User::KeepId).credentials);
    REQUIRE(dropped);
    CHECK(dropped->rights == Unprivileged);

    const Snapshot cut(Security::Restrict(*dropped, Basic).credentials);
    REQUIRE(cut);
    CHECK(cut->rights == Basic);

    const Snapshot raised(Security::ChangeUserIds(*cut, User::KeepId, 0, User::KeepId).credentials);
    REQUIRE(raised);
    CHECK(raised->user == 0);
    CHECK(raised->rights == Basic);
    CHECK(raised->permitted == Basic);
    CHECK((raised->flags & User::CredentialSetId) != 0);

    // A Restrict while the effective uid is 0 cuts permitted too.
    const Snapshot cut_at_root(Security::Restrict(*started, Basic).credentials);
    REQUIRE(cut_at_root);
    CHECK(cut_at_root->rights == Basic);
    const Snapshot back(
        Security::ChangeUserIds(*cut_at_root, User::KeepId, 1000, User::KeepId).credentials);
    const Snapshot again(Security::ChangeUserIds(*back, User::KeepId, 0, User::KeepId).credentials);
    REQUIRE(again);
    CHECK(again->rights == Basic);
}
