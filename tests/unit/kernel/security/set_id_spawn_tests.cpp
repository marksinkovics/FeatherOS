#include <catch2/catch_test_macros.hpp>

#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/security/signal_rule.h"
#include "kernel/security/view.h"
#include "kernel/terminal/terminal.h"
#include "user/syscall_abi.h"

#include <cstdint>

namespace
{

namespace Security = FeatherOS::Security;
namespace Terminals = FeatherOS::Terminals;
namespace User = FeatherOS::User;

constexpr uint32_t Setuid = User::ModeRegular | 04755;

Security::Snapshot User1000()
{
    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group = fields.real_group = fields.saved_group = 100;
    fields.permitted = fields.base = User::RightsAll;
    Security::Snapshot snapshot(Security::Create(fields));
    REQUIRE(snapshot);
    return snapshot;
}

Security::Snapshot SetIdChild()
{
    const Security::Snapshot caller = User1000();
    const Security::SetIdResult result =
        Security::WithBits(*caller, {Setuid, 0, 0, true}, false);
    REQUIRE(result.reset);
    REQUIRE(result.derived.credentials != nullptr);
    return Security::Snapshot(result.derived.credentials);
}

uint32_t OwnerOf(const Security::Credentials& credentials)
{
    return Security::Owner(credentials.real_user, credentials.user, credentials.saved_user);
}

Security::SignalSender Sender(const Security::Credentials& credentials)
{
    return {10, credentials.user, credentials.rights, 5, 3};
}

} // namespace

TEST_CASE("set id T7: a child made by WithBits is signalled as uid 0, also after seteuid(getuid())",
          "[security][signal][spawn]")
{
    const Security::Snapshot caller = User1000();
    const Security::Snapshot child = SetIdChild();
    CHECK(child->user == 0);
    CHECK(child->real_user == 1000);

    const Security::SignalTarget running = {20, false, OwnerOf(*child), 6, 4};
    CHECK_FALSE(Security::MaySignal(Sender(*caller), running, true, User::SignalTerminate));
    CHECK_FALSE(Security::MaySignal(Sender(*caller), running, true, User::SignalKill));

    const Security::Derived dropped = Security::ChangeUserIds(*child, User::KeepId, 1000, User::KeepId);
    REQUIRE(dropped.credentials != nullptr);
    const Security::Snapshot after(dropped.credentials);
    REQUIRE(after->user == 1000);
    const Security::SignalTarget lowered = {20, false, OwnerOf(*after), 6, 4};
    CHECK_FALSE(Security::MaySignal(Sender(*caller), lowered, true, User::SignalTerminate));
}

TEST_CASE("set id T7: SIGCONT reaches a stopped set-id child from its session",
          "[security][signal][spawn]")
{
    const Security::Snapshot caller = User1000();
    const Security::Snapshot child = SetIdChild();
    const Security::SignalTarget stopped = {20, false, OwnerOf(*child), 6, 3};
    CHECK(Security::MaySignal(Sender(*caller), stopped, false, User::SignalContinue));
    CHECK_FALSE(Security::MaySignal(Sender(*caller), stopped, false, User::SignalTerminate));
}

TEST_CASE("set id I24: the terminal rule takes the real uid, not the effective one",
          "[security][terminal][spawn]")
{
    const Security::Snapshot child = SetIdChild();
    REQUIRE(child->user == 0);
    CHECK_FALSE(Terminals::CallerFor(1, 2, child.Get()).real_root);

    Security::Fields root{};
    root.permitted = root.base = User::RightsAll;
    const Security::Snapshot real(Security::Create(root));
    REQUIRE(real);
    CHECK(Terminals::CallerFor(1, 2, real.Get()).real_root);

    Security::Fields mixed = Security::FieldsOf(*real);
    mixed.user = mixed.saved_user = 1000;
    const Security::Snapshot dropped(Security::Create(mixed));
    REQUIRE(dropped);
    CHECK(Terminals::CallerFor(1, 2, dropped.Get()).real_root);
    CHECK_FALSE(Terminals::CallerFor(1, 2, nullptr).real_root);
}

TEST_CASE("set id S3c-2: SameIds compares the three uids, the three gids and the groups",
          "[security][spawn]")
{
    const Security::Snapshot first = User1000();
    Security::Fields fields = Security::FieldsOf(*first);
    const Security::Snapshot same(Security::Create(fields));
    REQUIRE(same);
    CHECK(Security::SameIds(*first, *same));

    fields.permitted = 0;
    const Security::Snapshot fewer(Security::Create(fields));
    REQUIRE(fewer);
    CHECK(Security::SameIds(*first, *fewer));

    fields.saved_group = 7;
    const Security::Snapshot other_group(Security::Create(fields));
    REQUIRE(other_group);
    CHECK_FALSE(Security::SameIds(*first, *other_group));

    fields = Security::FieldsOf(*first);
    fields.groups[0] = 5;
    fields.group_count = 1;
    const Security::Snapshot with_group(Security::Create(fields));
    REQUIRE(with_group);
    CHECK_FALSE(Security::SameIds(*first, *with_group));

    const Security::ViewPath entry{"/tmp", 4, User::ViewRead};
    const Security::View* view = Security::MakeView(&entry, 1);
    REQUIRE(view != nullptr);
    fields = Security::FieldsOf(*first);
    fields.view = view;
    const Security::Snapshot confined(Security::Create(fields));
    Security::Release(view);
    REQUIRE(confined);
    CHECK_FALSE(Security::SameIds(*first, *confined));
    CHECK(Security::SameIds(*confined, *confined));
}
