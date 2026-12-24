#include <catch2/catch_test_macros.hpp>

#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/security/spawn_request.h"
#include "kernel/security/view.h"
#include "user/syscall_abi.h"

#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

User::SpawnRequest Empty()
{
    User::SpawnRequest request;
    std::memset(&request, 0, sizeof(request));
    return request;
}

uint64_t Parse(const User::SpawnRequest& request, Security::SpawnWithRequest* parsed = nullptr)
{
    Security::SpawnWithRequest scratch;
    return Security::ParseSpawnRequest(request, parsed != nullptr ? parsed : &scratch);
}

Security::Snapshot ParentWith(uint64_t rights, uint32_t user = 1000)
{
    Security::Fields fields = Security::FieldsOf(Security::Kernel);
    fields.user = fields.real_user = fields.saved_user = user;
    fields.permitted = rights;
    fields.base = rights;
    return Security::Snapshot(Security::Create(fields));
}

} // namespace

TEST_CASE("spawn request: the number and the size are the ABI's", "[security][spawn_request]")
{
    CHECK(static_cast<uint64_t>(User::SyscallNumber::SpawnWith) == 87);
    CHECK(User::LastSyscallNumber == User::SyscallNumber::FileSetFileTimes);
    CHECK(sizeof(User::SpawnRequest) == 80);
    CHECK(User::DefaultPageLimit == 16384);
    CHECK(User::MaximumPageLimit == 262144);
    CHECK(User::ResourceChildren == 6);
    CHECK(User::DefaultChildLimit == 16);
    CHECK(User::MaximumChildLimit == 128);
}

TEST_CASE("spawn request: an empty request is a plain Spawn", "[security][spawn_request]")
{
    Security::SpawnWithRequest parsed;
    REQUIRE(Parse(Empty(), &parsed) == 0);
    CHECK(parsed.spawn_flags == 0);
    CHECK_FALSE(parsed.choice.set_identity);
    CHECK_FALSE(parsed.choice.set_rights);
    CHECK_FALSE(parsed.set_file_mask);
    CHECK_FALSE(parsed.limit_descriptors);
    CHECK_FALSE(parsed.set_directory);

    User::SpawnRequest request = Empty();
    request.flags = User::SpawnBackground | User::SpawnSetGroup | (77ULL << User::SpawnGroupShift);
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.spawn_flags == request.flags);

    request.flags = User::SpawnSessionLeader;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.spawn_flags == User::SpawnSessionLeader);
}

TEST_CASE("spawn request: every reserved bit and every field without its flag is refused",
          "[security][spawn_request]")
{
    for (unsigned bit = 8; bit < 32; ++bit)
    {
        User::SpawnRequest request = Empty();
        request.flags = 1ULL << bit;
        INFO("flags bit " << bit);
        CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
    }
    // A group without SpawnSetGroup.
    for (unsigned bit = 32; bit < 64; ++bit)
    {
        User::SpawnRequest request = Empty();
        request.flags = 1ULL << bit;
        INFO("group bit " << bit);
        CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
        request.flags |= User::SpawnSetGroup;
        CHECK(Parse(request) == 0);
    }

    const auto refused = [](auto change)
    {
        User::SpawnRequest request = Empty();
        change(request);
        return Parse(request) == User::SyscallErrorInvalidArgument;
    };
    CHECK(refused([](User::SpawnRequest& r) { r.user = 1; }));
    CHECK(refused([](User::SpawnRequest& r) { r.group = 1; }));
    CHECK(refused([](User::SpawnRequest& r) { r.group_count = 1; }));
    CHECK(refused([](User::SpawnRequest& r) { r.file_mask = 022; }));
    CHECK(refused([](User::SpawnRequest& r) { r.groups[3] = 5; }));
    CHECK(refused([](User::SpawnRequest& r) { r.rights = 1; }));
    CHECK(refused([](User::SpawnRequest& r) { r.view = 0x1000; }));
    CHECK(refused([](User::SpawnRequest& r) { r.view_count = 1; }));
    CHECK(refused([](User::SpawnRequest& r) { r.descriptors = 3; }));
    CHECK(refused([](User::SpawnRequest& r) { r.working_directory = 0x2000; }));
    // The view's flag needs both its fields: 1 to 16 entries at an address.
    CHECK(refused([](User::SpawnRequest& r) { r.flags = User::SpawnSetView; }));
    CHECK(refused(
        [](User::SpawnRequest& r)
        {
            r.flags = User::SpawnSetView;
            r.view = 0x1000;
        }));
    CHECK(refused(
        [](User::SpawnRequest& r)
        {
            r.flags = User::SpawnSetView;
            r.view_count = 1;
        }));
    CHECK(refused(
        [](User::SpawnRequest& r)
        {
            r.flags = User::SpawnSetView;
            r.view = 0x1000;
            r.view_count = User::MaximumViewEntries + 1;
        }));
    CHECK(refused(
        [](User::SpawnRequest& r)
        {
            r.flags = User::SpawnSetView;
            r.view = 0x1000;
            r.view_count = 0xFFFFFFFF;
        }));
    CHECK(refused(
        [](User::SpawnRequest& r)
        {
            r.flags = User::SpawnSetIdentity;
            r.view_count = 1;
        }));
}

TEST_CASE("spawn request: an identity is bounded and its unused groups are zero",
          "[security][spawn_request]")
{
    User::SpawnRequest request = Empty();
    request.flags = User::SpawnSetIdentity;
    request.user = 1000;
    request.group = 100;
    request.group_count = 2;
    request.groups[0] = 27;
    request.groups[1] = 28;
    request.file_mask = 077;
    Security::SpawnWithRequest parsed;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.choice.set_identity);
    CHECK(parsed.choice.user == 1000);
    CHECK(parsed.choice.group == 100);
    CHECK(parsed.choice.group_count == 2);
    CHECK(parsed.choice.groups[1] == 28);
    CHECK(parsed.set_file_mask);
    CHECK(parsed.file_mask == 077);

    for (uint32_t count = User::MaximumGroups + 1; count < 70; count += 17)
    {
        User::SpawnRequest big = request;
        big.group_count = count;
        INFO("group_count " << count);
        CHECK(Parse(big) == User::SyscallErrorInvalidArgument);
    }
    User::SpawnRequest huge = request;
    huge.group_count = 0xFFFFFFFF;
    CHECK(Parse(huge) == User::SyscallErrorInvalidArgument);
    huge.group_count = 4;
    huge.groups[2] = 1;
    huge.groups[3] = 2;
    CHECK(Parse(huge) == 0);

    User::SpawnRequest stray = request;
    stray.groups[2] = 9;
    CHECK(Parse(stray) == User::SyscallErrorInvalidArgument);

    User::SpawnRequest mask = request;
    mask.file_mask = 01000;
    CHECK(Parse(mask) == User::SyscallErrorInvalidArgument);
    mask.file_mask = 0777;
    CHECK(Parse(mask) == 0);
}

TEST_CASE("spawn request: rights, descriptors and the directory each need their flag",
          "[security][spawn_request]")
{
    User::SpawnRequest request = Empty();
    request.flags = User::SpawnSetRights;
    request.rights = User::RightsAll;
    Security::SpawnWithRequest parsed;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.choice.set_rights);
    CHECK(parsed.choice.rights == User::RightsAll);
    // 0 asks for no right at all, which is not the same as not asking.
    request.rights = 0;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.choice.set_rights);
    CHECK(parsed.choice.rights == 0);
    request.rights = 1ULL << User::RightCount;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
    request.rights = 1ULL << 63;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);

    request = Empty();
    request.flags = User::SpawnLimitDescriptors;
    for (const uint32_t count : {0U, 3U, 255U, 1024U})
    {
        request.descriptors = count;
        INFO("descriptors " << count);
        REQUIRE(Parse(request, &parsed) == 0);
        CHECK(parsed.limit_descriptors);
        CHECK(parsed.descriptors == count);
    }
    request.descriptors = 1025;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
    request.descriptors = 0xFFFFFFFF;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);

    request = Empty();
    request.flags = User::SpawnSetDirectory;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
    request.working_directory = 0x7000;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.set_directory);
    CHECK(parsed.directory == 0x7000);
}

TEST_CASE("spawn request: a failed parse leaves the result as it was", "[security][spawn_request]")
{
    Security::SpawnWithRequest parsed;
    parsed.descriptors = 99;
    User::SpawnRequest request = Empty();
    request.flags = User::SpawnLimitDescriptors;
    request.descriptors = 5000;
    REQUIRE(Parse(request, &parsed) == User::SyscallErrorInvalidArgument);
    CHECK(parsed.descriptors == 99);
    CHECK_FALSE(parsed.limit_descriptors);
}

TEST_CASE("spawn request: the cap on children has a ceiling that Identity raises",
          "[security][spawn_request]")
{
    const Security::Snapshot plain = ParentWith(User::RightSignal);
    const Security::Snapshot identity = ParentWith(User::RightIdentity);
    CHECK(Security::ChildLimitCeiling(*plain) == 16);
    CHECK(Security::ChildLimitCeiling(*identity) == 128);
    CHECK(Security::ChildLimitCeiling(Security::Kernel) == 128);

    const auto check = [](const Security::Credentials& who, uint64_t current, uint64_t maximum)
    { return Security::CheckChildLimits(who, User::ResourceLimits{current, maximum}); };
    CHECK(check(*plain, 16, 16) == 0);
    CHECK(check(*plain, 0, 16) == 0);
    CHECK(check(*plain, 17, 17) == User::SyscallErrorNotPermitted);
    CHECK(check(*plain, 16, 17) == User::SyscallErrorNotPermitted);
    CHECK(check(*plain, 5, 4) == User::SyscallErrorInvalidArgument);
    CHECK(check(*identity, 128, 128) == 0);
    CHECK(check(*identity, 17, 128) == 0);
    CHECK(check(*identity, 129, 129) == User::SyscallErrorNotPermitted);
    CHECK(check(*identity, 1, UINT64_MAX) == User::SyscallErrorNotPermitted);
    CHECK(check(*identity, UINT64_MAX, 1) == User::SyscallErrorInvalidArgument);
    // Restrict takes the ceiling back with the right.
    const Security::Snapshot dropped(Security::Restrict(*identity, User::RightSignal).credentials);
    CHECK(Security::ChildLimitCeiling(*dropped) == 16);
}

TEST_CASE("spawn request: a page limit needs no flag, has a ceiling and is bounded by Identity",
          "[security][spawn_request]")
{
    Security::SpawnWithRequest parsed;
    User::SpawnRequest request = Empty();
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.page_limit == 0);
    request.page_limit = User::DefaultPageLimit;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.page_limit == User::DefaultPageLimit);
    request.page_limit = User::MaximumPageLimit;
    REQUIRE(Parse(request, &parsed) == 0);
    CHECK(parsed.page_limit == User::MaximumPageLimit);
    request.page_limit = User::MaximumPageLimit + 1;
    CHECK(Parse(request, &parsed) == User::SyscallErrorInvalidArgument);
    CHECK(parsed.page_limit == User::MaximumPageLimit);
    request.page_limit = 0;
    request.reserved = 1;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);

    const Security::Snapshot plain = ParentWith(User::RightSignal);
    const Security::Snapshot identity = ParentWith(User::RightIdentity);
    CHECK(Security::CheckPageLimit(*plain, 0) == 0);
    CHECK(Security::CheckPageLimit(*plain, 1) == 0);
    CHECK(Security::CheckPageLimit(*plain, User::DefaultPageLimit) == 0);
    CHECK(Security::CheckPageLimit(*plain, User::DefaultPageLimit + 1) ==
          User::SyscallErrorNotPermitted);
    CHECK(Security::CheckPageLimit(*plain, User::MaximumPageLimit) ==
          User::SyscallErrorNotPermitted);
    CHECK(Security::CheckPageLimit(*identity, User::DefaultPageLimit + 1) == 0);
    CHECK(Security::CheckPageLimit(*identity, User::MaximumPageLimit) == 0);
    CHECK(Security::CheckPageLimit(Security::Kernel, User::MaximumPageLimit) == 0);
    const Security::Snapshot dropped(Security::Restrict(*identity, User::RightSignal).credentials);
    CHECK(Security::CheckPageLimit(*dropped, User::DefaultPageLimit + 1) ==
          User::SyscallErrorNotPermitted);
    const Security::Snapshot pages = ParentWith(User::RightPages);
    CHECK(Security::CheckPageLimit(*pages, User::DefaultPageLimit + 1) == 0);
    CHECK(Security::CheckPageLimit(*pages, User::MaximumPageLimit) == 0);
    const Security::Snapshot pages_dropped(
        Security::Restrict(*pages, User::RightSignal).credentials);
    CHECK(Security::CheckPageLimit(*pages_dropped, User::DefaultPageLimit + 1) ==
          User::SyscallErrorNotPermitted);
}

TEST_CASE("spawn request: the view's flag with 1 to 16 entries is parsed",
          "[security][spawn_request]")
{
    for (const uint32_t count : {1U, 2U, 15U, User::MaximumViewEntries})
    {
        User::SpawnRequest request = Empty();
        request.flags = User::SpawnSetView;
        request.view = 0x1000;
        request.view_count = count;
        Security::SpawnWithRequest parsed;
        REQUIRE(Parse(request, &parsed) == 0);
        CHECK(parsed.choice.set_view);
        CHECK(parsed.choice.view == nullptr);
        CHECK(parsed.view == 0x1000);
        CHECK(parsed.view_count == count);
        CHECK_FALSE(parsed.choice.set_identity);
        CHECK_FALSE(parsed.choice.set_rights);
    }
    Security::SpawnWithRequest plain;
    REQUIRE(Parse(Empty(), &plain) == 0);
    CHECK_FALSE(plain.choice.set_view);
    CHECK(plain.view == 0);
    CHECK(plain.view_count == 0);

    // The view joins the other fields; an identity does not excuse a missing address.
    User::SpawnRequest request = Empty();
    request.flags = User::SpawnSetView | User::SpawnSetRights | User::SpawnSetDirectory;
    request.view = 0x1000;
    request.view_count = 3;
    request.rights = User::RightSignal;
    request.working_directory = 0x2000;
    Security::SpawnWithRequest both;
    REQUIRE(Parse(request, &both) == 0);
    CHECK(both.choice.set_view);
    CHECK(both.choice.set_rights);
    request.view = 0;
    CHECK(Parse(request) == User::SyscallErrorInvalidArgument);
}

TEST_CASE("spawn request T1: random requests through the parser and Derive stay inside the parent",
          "[security][spawn_request][derive]")
{
    std::mt19937_64 random(0x5EED);
    uint64_t accepted = 0;
    for (unsigned round = 0; round < 100000; ++round)
    {
        // Mostly requests whose fields follow their flags, with now and then a stray one.
        User::SpawnRequest request = Empty();
        request.flags = random() & 0xFF;
        if ((request.flags & User::SpawnSetGroup) != 0)
        {
            request.flags |= (random() % 100) << User::SpawnGroupShift;
        }
        if ((random() & 15) == 0)
        {
            request.flags |= random() & ~0xFFULL;
        }
        const bool stray = (random() & 15) == 0;
        if ((request.flags & User::SpawnSetIdentity) != 0 || stray)
        {
            request.user =
                random() % 4 == 0 ? User::KeepId : static_cast<uint32_t>(random() % 3 * 500);
            request.group = static_cast<uint32_t>(random() % 3 * 50);
            request.group_count = static_cast<uint32_t>(random() % 6);
            request.file_mask = static_cast<uint32_t>(random() % 0x300);
            for (uint32_t index = 0; index < request.group_count && index < User::MaximumGroups;
                 ++index)
            {
                request.groups[index] = static_cast<uint32_t>(random() % 40);
            }
        }
        if ((request.flags & User::SpawnSetRights) != 0 || stray)
        {
            request.rights = random() & ((1ULL << 13) - 1);
        }
        if ((request.flags & User::SpawnLimitDescriptors) != 0 || stray)
        {
            request.descriptors = static_cast<uint32_t>(random() % 1100);
        }
        if ((request.flags & User::SpawnSetDirectory) != 0 || stray)
        {
            request.working_directory = random() & 1 ? 0x1000 : 0;
        }
        if ((request.flags & User::SpawnSetView) != 0)
        {
            request.view = random() % 8 == 0 ? 0 : 8;
            request.view_count = static_cast<uint32_t>(random() % 20);
        }

        Security::SpawnWithRequest parsed;
        if (Security::ParseSpawnRequest(request, &parsed) != 0)
        {
            continue;
        }
        ++accepted;
        REQUIRE((request.view_count != 0) == ((request.flags & User::SpawnSetView) != 0));
        REQUIRE(parsed.view_count <= User::MaximumViewEntries);
        REQUIRE(parsed.choice.view == nullptr);
        REQUIRE(parsed.choice.group_count <= User::MaximumGroups);
        REQUIRE(parsed.descriptors <= User::MaximumDescriptorLimit);
        REQUIRE((parsed.file_mask & ~0777U) == 0);
        REQUIRE((parsed.choice.rights & ~User::RightsAll) == 0);

        const uint64_t parent_rights = random() & User::RightsAll;
        const Security::Snapshot parent = ParentWith(parent_rights, random() % 2 == 0 ? 0 : 1000);
        // The syscall builds the chosen view; here the parent has none, so any view is within it.
        Security::SpawnChoice choice = parsed.choice;
        choice.set_view = false;
        const Security::Derived derived = Security::Derive(*parent, choice);
        if (derived.credentials == nullptr)
        {
            continue;
        }
        const Security::Snapshot child(derived.credentials);
        REQUIRE((child->rights & ~parent->rights) == 0);
        REQUIRE((child->permitted & ~parent->rights) == 0);
        REQUIRE((child->base & ~parent->rights) == 0);
        if (!parsed.choice.set_identity ||
            (child->user == parent->user && child->real_user == parent->real_user &&
             child->saved_user == parent->saved_user))
        {
            REQUIRE(child->real_user == parent->real_user);
        }
        else
        {
            REQUIRE((parent->rights & User::RightIdentity) != 0);
        }
    }
    CHECK(accepted > 1000);
}

namespace
{

struct Entry
{
    std::string path;
    uint32_t access;
};

// A view as plain data, to model Derive's rule without ViewAllows: every bit of every chosen entry
// must be given by some outer entry that holds its path ('/' ends a component).
bool Holds(const std::string& outer, const std::string& path)
{
    return outer == "/" || path == outer ||
           (path.size() > outer.size() && path.compare(0, outer.size(), outer) == 0 &&
            path[outer.size()] == '/');
}

bool ModelWithin(const std::vector<Entry>& chosen, const std::vector<Entry>* outer)
{
    if (outer == nullptr)
    {
        return true;
    }
    for (const Entry& entry : chosen)
    {
        for (uint32_t bit = 1; bit <= 4; bit <<= 1)
        {
            if ((entry.access & bit) == 0)
            {
                continue;
            }
            bool given = false;
            for (const Entry& held : *outer)
            {
                given = given || ((held.access & bit) != 0 && Holds(held.path, entry.path));
            }
            if (!given)
            {
                return false;
            }
        }
    }
    return true;
}

const Security::View* Build(const std::vector<Entry>& entries)
{
    std::vector<Security::ViewPath> paths;
    for (const Entry& entry : entries)
    {
        paths.push_back(
            {entry.path.c_str(), static_cast<uint32_t>(entry.path.size()), entry.access});
    }
    return Security::MakeView(paths.data(), static_cast<uint32_t>(paths.size()));
}

} // namespace

TEST_CASE("spawn request T1: random SpawnWith chains with views stay within their spawner's (V1)",
          "[security][spawn_request][derive][view]")
{
    std::mt19937_64 random(0xB1E5);
    const char* pool[] = {"/",     "/a",    "/a/b",    "/a/b/c",     "/ab",
                          "/a/bc", "/home", "/home/u", "/home/user", "/z"};
    const uint64_t views = Security::LiveViewCount();
    const uint64_t objects = Security::LiveCount();
    uint64_t narrowed = 0;
    uint64_t refused = 0;
    for (unsigned round = 0; round < 100000; ++round)
    {
        std::vector<Entry> current;
        Security::Snapshot holder = ParentWith(User::RightsAll);
        bool confined = false;
        for (unsigned generation = 0; generation < 4; ++generation)
        {
            Security::SpawnChoice choice;
            std::vector<Entry> chosen;
            const unsigned kind = static_cast<unsigned>(random() % 4);
            if (kind != 0)
            {
                const unsigned count = 1 + static_cast<unsigned>(random() % 3);
                for (unsigned index = 0; index < count; ++index)
                {
                    chosen.push_back(
                        {pool[random() % 10], 1 + static_cast<uint32_t>(random() % 7)});
                }
            }
            const Security::View* made = chosen.empty() ? nullptr : Build(chosen);
            choice.set_view = made != nullptr;
            choice.view = made;
            const bool expected =
                !choice.set_view || ModelWithin(chosen, confined ? &current : nullptr);

            const Security::Derived derived = Security::Derive(*holder, choice);
            Security::Release(made);
            if (!expected)
            {
                REQUIRE(derived.credentials == nullptr);
                REQUIRE(derived.error == User::SyscallErrorNotPermitted);
                ++refused;
                break;
            }
            REQUIRE(derived.credentials != nullptr);
            Security::Snapshot child(derived.credentials);
            if (choice.set_view)
            {
                REQUIRE(child->view != nullptr);
                REQUIRE(child->view->count == chosen.size());
                current = chosen;
                confined = true;
                ++narrowed;
            }
            else
            {
                REQUIRE(child->view == holder->view);
            }
            holder = std::move(child);
        }
    }
    CHECK(narrowed > 10000);
    CHECK(refused > 1000);
    CHECK(Security::LiveViewCount() == views);
    CHECK(Security::LiveCount() == objects);
}

namespace
{

constexpr uint64_t NotInherited = User::RightService | User::RightIdentity;

Security::Snapshot RootWith(uint64_t permitted, uint64_t base)
{
    Security::Fields fields = Security::FieldsOf(Security::Kernel);
    fields.permitted = permitted;
    fields.base = base;
    return Security::Snapshot(Security::Create(fields));
}

Security::Snapshot Child(const Security::Credentials& parent, const Security::SpawnChoice* choice)
{
    const Security::Derived derived = Security::DeriveForChild(parent, choice);
    REQUIRE(derived.credentials != nullptr);
    return Security::Snapshot(derived.credentials);
}

} // namespace

TEST_CASE("spawn request L1: an identity without rights is a user without Service and Identity",
          "[security][spawn_request][derive]")
{
    // Uid 0's checks see `permitted`, whatever `base` is; the child's two sets are equal and
    // lose the two rights that are never passed on by accident, for every mix of the parent's.
    const uint64_t sets[] = {User::RightsAll,
                             User::RightSignal,
                             User::RightSignal | NotInherited,
                             NotInherited,
                             User::RightsAll & ~User::RightSignal,
                             0};
    for (const uint64_t permitted : sets)
    {
        for (const uint64_t base : sets)
        {
            INFO("permitted " << permitted << " base " << base);
            const Security::Snapshot parent = RootWith(permitted, base);
            REQUIRE(parent->rights == permitted);

            Security::SpawnChoice user;
            user.set_identity = true;
            user.user = 1000;
            user.group = 100;
            if ((permitted & User::RightIdentity) == 0)
            {
                CHECK(Security::DeriveForChild(*parent, &user).error ==
                      User::SyscallErrorNotPermitted);
                continue;
            }
            const Security::Snapshot child = Child(*parent, &user);
            CHECK(child->permitted == (permitted & ~NotInherited));
            CHECK(child->base == child->permitted);
            CHECK((child->rights & NotInherited) == 0);

            // Uid 0 as the target is the parent's own identity: nothing is cut.
            Security::SpawnChoice root = user;
            root.user = 0;
            root.group = 0;
            const Security::Snapshot kept = Child(*parent, &root);
            CHECK(kept->permitted == permitted);
            CHECK(kept->base == base);

            // Asking for rights is the way to have them, within the parent's.
            Security::SpawnChoice asked = user;
            asked.set_rights = true;
            asked.rights = permitted;
            const Security::Snapshot given = Child(*parent, &asked);
            CHECK(given->permitted == permitted);
            CHECK(given->base == permitted);
        }
    }
}

TEST_CASE("spawn request: the cap in force is the cap set, never above the ceiling now",
          "[security][spawn_request]")
{
    const Security::Snapshot identity = ParentWith(User::RightIdentity | User::RightSignal);
    CHECK(Security::EffectiveChildLimit(128, *identity) == 128);
    CHECK(Security::EffectiveChildLimit(40, *identity) == 40);
    CHECK(Security::EffectiveChildLimit(0, *identity) == 0);
    const Security::Snapshot dropped(Security::Restrict(*identity, User::RightSignal).credentials);
    CHECK(Security::EffectiveChildLimit(128, *dropped) == 16);
    CHECK(Security::EffectiveChildLimit(16, *dropped) == 16);
    CHECK(Security::EffectiveChildLimit(5, *dropped) == 5);
    CHECK(Security::EffectiveChildLimit(1000, Security::Kernel) == 128);
}

TEST_CASE("spawn request M1: a change by another thread before the link reaches the child",
          "[security][spawn_request][derive]")
{
    // The steps of Process::Spawn: take the parent's object, derive the child's from it, and at
    // the link (the slot's lock held there) link only if the slot still holds the object the
    // child came from, else derive again. `between` runs where another thread could act.
    const auto link = [](Security::Slot& slot, unsigned& derivations, auto between)
    {
        Security::Snapshot parent = slot.Take();
        for (;;)
        {
            ++derivations;
            Security::Snapshot child = Child(*parent, nullptr);
            between(slot);
            if (slot.Holds(parent))
            {
                return child;
            }
            parent = slot.Take();
        }
    };
    const auto restrict_to = [](Security::Slot& slot, uint64_t mask)
    {
        const Security::Snapshot seen = slot.Take();
        const Security::Derived cut = Security::Restrict(*seen, mask);
        REQUIRE(cut.credentials != nullptr);
        REQUIRE(slot.ReplaceIf(seen, cut.credentials));
    };

    SECTION("nothing changes: one derivation")
    {
        Security::Slot slot(Security::Acquire(&Security::Kernel));
        unsigned derivations = 0;
        const Security::Snapshot child = link(slot, derivations, [](Security::Slot&) {});
        CHECK(derivations == 1);
        CHECK(child->rights == User::RightsAll);
        Security::Release(slot.Detach());
    }
    SECTION("a Restrict in between is in the child")
    {
        Security::Slot slot(Security::Create(Security::FieldsOf(Security::Kernel)));
        unsigned derivations = 0;
        bool done = false;
        const Security::Snapshot child = link(slot, derivations,
                                              [&](Security::Slot& s)
                                              {
                                                  if (!done)
                                                  {
                                                      done = true;
                                                      restrict_to(s, User::RightSignal);
                                                  }
                                              });
        CHECK(derivations == 2);
        CHECK(child->rights == User::RightSignal);
        CHECK(child->permitted == User::RightSignal);
        CHECK(child->base == User::RightSignal);
        Security::Release(slot.Detach());
    }
    SECTION("a change of ids in between, and a second Restrict after it")
    {
        Security::Slot slot(Security::Create(Security::FieldsOf(Security::Kernel)));
        unsigned derivations = 0;
        unsigned step = 0;
        const Security::Snapshot child =
            link(slot, derivations,
                 [&](Security::Slot& s)
                 {
                     if (step == 0)
                     {
                         const Security::Snapshot seen = s.Take();
                         const Security::Derived ids =
                             Security::ChangeUserIds(*seen, 1000, 1000, 1000);
                         REQUIRE(ids.credentials != nullptr);
                         REQUIRE(s.ReplaceIf(seen, ids.credentials));
                     }
                     else if (step == 1)
                     {
                         restrict_to(s, User::RightSignal | User::RightService);
                     }
                     ++step;
                 });
        CHECK(derivations == 3);
        // A real uid of 1000 passes on neither Service nor Identity, and the Restrict is in.
        CHECK(child->real_user == 1000);
        CHECK(child->rights == User::RightSignal);
        Security::Release(slot.Detach());
    }
    SECTION("a snapshot of an old object does not hold once the slot changed, whatever the address")
    {
        Security::Slot slot(Security::Create(Security::FieldsOf(Security::Kernel)));
        const Security::Snapshot old = slot.Take();
        restrict_to(slot, User::RightSignal);
        CHECK_FALSE(slot.Holds(old));
        CHECK(slot.Holds(slot.Take()));
        CHECK_FALSE(slot.Holds(Security::Snapshot()));
        CHECK(slot.Peek() == slot.Take().Get());
        Security::Release(slot.Detach());
    }
}
