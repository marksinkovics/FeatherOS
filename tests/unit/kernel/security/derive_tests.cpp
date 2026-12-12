#include <catch2/catch_test_macros.hpp>

#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/security/view.h"
#include "user/syscall_abi.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <initializer_list>
#include <random>
#include <set>
#include <string.h>
#include <thread>
#include <utility>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

using Security::Credentials;
using Security::Derived;
using Security::Snapshot;
using Set = std::set<unsigned>;

constexpr unsigned IdentityBit = 0;
constexpr unsigned ElevateBit = 1;
constexpr unsigned ServiceBit = 10;
constexpr uint32_t Keep = User::KeepId;

Set ToSet(uint64_t mask)
{
    Set set;
    for (unsigned bit = 0; bit < 64; ++bit)
    {
        if (((mask >> bit) & 1U) != 0)
        {
            set.insert(bit);
        }
    }
    return set;
}

uint64_t ToMask(const Set& set)
{
    uint64_t mask = 0;
    for (const unsigned bit : set)
    {
        mask |= 1ULL << bit;
    }
    return mask;
}

Set Intersect(const Set& left, const Set& right)
{
    Set result;
    for (const unsigned bit : left)
    {
        if (right.count(bit) != 0)
        {
            result.insert(bit);
        }
    }
    return result;
}

bool Subset(const Set& inner, const Set& outer)
{
    for (const unsigned bit : inner)
    {
        if (outer.count(bit) == 0)
        {
            return false;
        }
    }
    return true;
}

// Three uids, three gids and three sets of rights, written from the design's text and not from
// the code under test: what the process has, as sets.
struct Model
{
    std::array<uint32_t, 3> users{};  // real, effective, saved
    std::array<uint32_t, 3> groups{}; // real, effective, saved
    std::vector<uint32_t> supplementary;
    Set permitted;
    Set base;
    bool set_id = false;
};

Set Rights(const Model& model)
{
    return model.users[1] == 0 ? model.permitted : Intersect(model.permitted, model.base);
}

bool NoUidIsZero(const Model& model)
{
    return model.users[0] != 0 && model.users[1] != 0 && model.users[2] != 0;
}

Security::Fields ToFields(const Model& model)
{
    Security::Fields fields{};
    fields.real_user = model.users[0];
    fields.user = model.users[1];
    fields.saved_user = model.users[2];
    fields.real_group = model.groups[0];
    fields.group = model.groups[1];
    fields.saved_group = model.groups[2];
    fields.group_count = static_cast<uint32_t>(model.supplementary.size());
    for (size_t index = 0; index < model.supplementary.size(); ++index)
    {
        fields.groups[index] = model.supplementary[index];
    }
    fields.flags = model.set_id ? User::CredentialSetId : 0;
    fields.permitted = ToMask(model.permitted);
    fields.base = ToMask(model.base);
    return fields;
}

Snapshot Make(const Model& model)
{
    const Credentials* credentials = Security::Create(ToFields(model));
    REQUIRE(credentials != nullptr);
    return Snapshot(credentials);
}

Model ModelOf(const Credentials& credentials)
{
    Model model;
    model.users = {credentials.real_user, credentials.user, credentials.saved_user};
    model.groups = {credentials.real_group, credentials.group, credentials.saved_group};
    for (uint32_t index = 0; index < credentials.group_count; ++index)
    {
        model.supplementary.push_back(credentials.groups[index]);
    }
    model.permitted = ToSet(credentials.permitted);
    model.base = ToSet(credentials.base);
    model.set_id = (credentials.flags & User::CredentialSetId) != 0;
    return model;
}

bool Matches(const Model& model, const Credentials& credentials)
{
    const Security::Fields expected = ToFields(model);
    bool same = credentials.real_user == expected.real_user && credentials.user == expected.user &&
                credentials.saved_user == expected.saved_user &&
                credentials.real_group == expected.real_group &&
                credentials.group == expected.group &&
                credentials.saved_group == expected.saved_group &&
                credentials.group_count == expected.group_count &&
                credentials.flags == expected.flags &&
                credentials.permitted == expected.permitted && credentials.base == expected.base &&
                credentials.view == nullptr && credentials.rights == ToMask(Rights(model));
    for (uint32_t index = 0; index < User::MaximumGroups; ++index)
    {
        same = same && credentials.groups[index] == expected.groups[index];
    }
    return same;
}

struct Outcome
{
    uint64_t error = 0;
    Model model;
};

Outcome ModelDerive(const Model& parent, const Security::SpawnChoice& choice)
{
    Outcome outcome;
    bool valid = choice.group_count <= User::MaximumGroups && choice.user != Keep &&
                 choice.group != Keep;
    for (uint32_t index = 0; index < choice.group_count && index < User::MaximumGroups; ++index)
    {
        valid = valid && choice.groups[index] != Keep;
    }
    if (!valid)
    {
        outcome.error = User::SyscallErrorInvalidArgument;
        return outcome;
    }
    const Set parent_rights = Rights(parent);
    Set cut;
    if (choice.set_rights)
    {
        cut = ToSet(choice.rights);
        if (!Subset(cut, parent_rights))
        {
            outcome.error = User::SyscallErrorNotPermitted;
            return outcome;
        }
    }
    else
    {
        for (unsigned bit = 0; bit < 64; ++bit)
        {
            cut.insert(bit);
        }
        // A child that is a user's, by its parent or by the identity it is given, gets neither
        // Service nor Identity unless it asks (D14).
        if (parent.users[0] != 0 || (choice.set_identity && choice.user != 0))
        {
            cut.erase(ServiceBit);
            cut.erase(IdentityBit);
        }
    }

    Model child = parent;
    const std::vector<uint32_t> asked(choice.groups, choice.groups + choice.group_count);
    const bool same = choice.set_identity && parent.users[0] == choice.user &&
                      parent.users[1] == choice.user && parent.users[2] == choice.user &&
                      parent.groups[0] == choice.group && parent.groups[1] == choice.group &&
                      parent.groups[2] == choice.group && parent.supplementary == asked;
    if (choice.set_identity && !same)
    {
        if (parent_rights.count(IdentityBit) == 0)
        {
            outcome.error = User::SyscallErrorNotPermitted;
            return outcome;
        }
        child.users = {choice.user, choice.user, choice.user};
        child.groups = {choice.group, choice.group, choice.group};
        child.supplementary = asked;
        child.set_id = false;
        child.permitted = Intersect(parent_rights, cut);
        child.base = child.permitted;
    }
    else
    {
        child.permitted = Intersect(parent.permitted, cut);
        child.base = Intersect(parent.base, cut);
    }
    outcome.model = child;
    return outcome;
}

Model ModelSpawn(const Model& parent)
{
    Model child = parent;
    if (parent.users[0] != 0)
    {
        for (const unsigned bit : {IdentityBit, ServiceBit})
        {
            child.permitted.erase(bit);
            child.base.erase(bit);
        }
    }
    return child;
}

Outcome ModelChange(const Model& current, std::array<uint32_t, 3> asked, bool groups)
{
    Outcome outcome;
    const std::array<uint32_t, 3>& have = groups ? current.groups : current.users;
    std::array<uint32_t, 3> now{};
    for (size_t index = 0; index < 3; ++index)
    {
        now[index] = asked[index] == Keep ? have[index] : asked[index];
    }
    const bool privileged = current.users[1] == 0 && Rights(current).count(IdentityBit) != 0;
    bool foreign = false;
    for (const uint32_t id : now)
    {
        if (id != have[0] && id != have[1] && id != have[2])
        {
            foreign = true;
        }
    }
    outcome.model = current;
    if (now == have)
    {
        return outcome;
    }
    if (foreign && !privileged)
    {
        outcome.error = User::SyscallErrorNotPermitted;
        return outcome;
    }
    if (groups)
    {
        outcome.model.groups = now;
        return outcome;
    }
    outcome.model.users = now;
    if (foreign || (have[0] == 0 && now[0] != 0))
    {
        outcome.model.supplementary.clear();
    }
    if (NoUidIsZero(outcome.model))
    {
        outcome.model.permitted = Intersect(outcome.model.permitted, outcome.model.base);
    }
    return outcome;
}

struct BitsOutcome
{
    Model model;
    bool reset = false;
};

// 5.9 as text, with the owner's decisions of 2026-12-04: the bits count with an execute bit, and
// only an effective uid going from not 0 to 0 touches permitted and base.
BitsOutcome ModelBits(const Model& child, const Security::ProgramNode& node, bool chosen)
{
    BitsOutcome outcome;
    outcome.model = child;
    const bool sets_user = (node.mode & 04000) != 0 && (node.mode & 0100) != 0;
    const bool sets_group = (node.mode & 02000) != 0 && (node.mode & 0010) != 0;
    const bool counts = (node.mode & User::ModeTypeMask) == User::ModeRegular &&
                        node.set_id_volume && (sets_user || sets_group) &&
                        Rights(child).count(ElevateBit) != 0 && !chosen;
    if (!counts)
    {
        return outcome;
    }
    Model& result = outcome.model;
    if (sets_user)
    {
        result.users[1] = result.users[2] = node.owner;
    }
    if (sets_group)
    {
        result.groups[1] = result.groups[2] = node.group;
    }
    if (child.users[1] != 0 && result.users[1] == 0)
    {
        result.permitted = ToSet(User::RightsAll);
        result.base = Rights(child);
    }
    else if (NoUidIsZero(result))
    {
        result.permitted = Intersect(result.permitted, result.base);
    }
    outcome.reset = result.users[0] != result.users[1] || result.groups[0] != result.groups[1];
    if (outcome.reset)
    {
        result.set_id = true;
    }
    return outcome;
}

Model ModelRestrict(const Model& current, uint64_t mask)
{
    Model result = current;
    result.permitted = Intersect(current.permitted, ToSet(mask));
    result.base = Intersect(current.base, ToSet(mask));
    return result;
}

class Random
{
public:
    explicit Random(uint64_t seed) : engine(seed) {}

    uint32_t Below(uint32_t limit)
    {
        return static_cast<uint32_t>(engine() % limit);
    }

    uint32_t Id()
    {
        static constexpr uint32_t pool[] = {0, 0, 1, 1000, 1000, 1001, 2000};
        return pool[Below(7)];
    }

    uint32_t IdOrKeep()
    {
        return Below(3) == 0 ? Keep : Id();
    }

    uint64_t Rights()
    {
        switch (Below(6))
        {
        case 0:
            return User::RightsAll;
        case 1:
            return 0;
        case 2:
            return (engine() & User::RightsAll) | (1ULL << (12 + Below(52)));
        default:
            return engine() & User::RightsAll;
        }
    }

    Model RandomModel()
    {
        Model model;
        for (size_t index = 0; index < 3; ++index)
        {
            model.users[index] = Id();
            model.groups[index] = Id();
        }
        const uint32_t groups = Below(5);
        for (uint32_t index = 0; index < groups; ++index)
        {
            model.supplementary.push_back(10 + Below(4));
        }
        model.permitted = ToSet(engine() & User::RightsAll);
        model.base = ToSet(engine() & User::RightsAll);
        if (Below(4) == 0)
        {
            model.permitted = ToSet(User::RightsAll);
        }
        if (NoUidIsZero(model))
        {
            model.permitted = Intersect(model.permitted, model.base);
        }
        model.set_id = Below(5) == 0;
        return model;
    }

    Security::ProgramNode Node()
    {
        static constexpr uint32_t types[] = {User::ModeRegular,   User::ModeRegular,
                                             User::ModeRegular,   User::ModeRegular,
                                             User::ModeDirectory, User::ModeSymbolicLink};
        Security::ProgramNode node{};
        node.mode = types[Below(6)] | (static_cast<uint32_t>(engine()) & 07777);
        node.owner = Id();
        node.group = Id();
        node.set_id_volume = Below(5) != 0;
        return node;
    }

    Security::SpawnChoice Choice()
    {
        Security::SpawnChoice choice;
        choice.set_identity = Below(2) == 0;
        choice.user = Below(25) == 0 ? Keep : Id();
        choice.group = Below(25) == 0 ? Keep : Id();
        choice.group_count = Below(6);
        for (uint32_t& group : choice.groups)
        {
            group = Below(25) == 0 ? Keep : 10 + Below(4);
        }
        choice.set_rights = Below(2) == 0;
        choice.rights = Rights();
        return choice;
    }

private:
    std::mt19937_64 engine;
};

// Facts that hold whatever the model says: they are the design's invariants, not its rules.
void CheckInvariants(const Credentials& credentials)
{
    CHECK(credentials.rights == Security::Effective(credentials.permitted, credentials.base,
                                                    credentials.user));
    CHECK((credentials.rights & ~credentials.permitted) == 0);
    // I3: nothing a process without a uid 0 has lies outside its base.
    if (credentials.real_user != 0 && credentials.user != 0 && credentials.saved_user != 0)
    {
        CHECK((credentials.rights & ~credentials.base) == 0);
    }
    CHECK(credentials.group_count <= User::MaximumGroups);
}

void Expect(const Derived& derived, const Outcome& expected)
{
    if (expected.error != 0)
    {
        CHECK(derived.credentials == nullptr);
        CHECK(derived.error == expected.error);
        return;
    }
    REQUIRE(derived.credentials != nullptr);
    CHECK(derived.error == 0);
    CHECK(Matches(expected.model, *derived.credentials));
}

} // namespace

TEST_CASE("credentials: counting, snapshots and the kernel's own", "[security][credentials]")
{
    Security::Fields fields{};
    fields.permitted = fields.base = 0x30;
    fields.user = 5;
    const Credentials* created = Security::Create(fields);
    REQUIRE(created != nullptr);
    CHECK(created->references.load() == 1);
    CHECK(created->rights == 0x30);

    Security::Acquire(created);
    CHECK(created->references.load() == 2);
    Security::Release(created);
    CHECK(created->references.load() == 1);

    Snapshot first(created);
    CHECK(first->user == 5);
    Snapshot second(std::move(first));
    CHECK(second.Get() == created);
    Snapshot third;
    third = std::move(second);
    CHECK(third.Get() == created);
    CHECK(created->references.load() == 1);
    const Credentials* detached = third.Detach();
    CHECK(detached == created);
    CHECK(third.Get() == nullptr);
    Security::Release(detached);

    const Credentials* none = nullptr;
    Security::Release(none);
    CHECK(Security::Acquire(none) == nullptr);

    // The kernel's own object is static: nothing counts it, so nothing frees it.
    const uint32_t before = Security::Kernel.references.load();
    for (int round = 0; round < 3; ++round)
    {
        Snapshot adopted(&Security::Kernel);
        Snapshot acquired(Security::Acquire(&Security::Kernel));
        Security::Slot slot(&Security::Kernel);
        const Snapshot taken = slot.Take();
        CHECK(taken.Get() == &Security::Kernel);
        Security::Release(&Security::Kernel);
    }
    CHECK(Security::Kernel.references.load() == before);
    CHECK(Security::Kernel.user == 0);
    CHECK(Security::Kernel.rights == User::RightsAll);
    CHECK(Security::Kernel.permitted == User::RightsAll);
    CHECK(Security::Kernel.base == User::RightsAll);
    CHECK(Security::Kernel.view == nullptr);
}

TEST_CASE("credentials: a slot swaps only what its caller saw", "[security][credentials]")
{
    Security::Fields fields{};
    fields.permitted = fields.base = 0xFF;
    fields.user = fields.real_user = fields.saved_user = 1000;
    const Credentials* one = Security::Create(fields);
    Security::Slot slot(one);

    const Snapshot first = slot.Take();
    const Snapshot second = slot.Take();
    CHECK(one->references.load() == 3);

    // Two changes derived from the same object: the first to swap wins, the other is told and
    // derives again from the result, so the final object has both cuts.
    const Derived left = Security::Restrict(*first, 0x0F);
    const Derived right = Security::Restrict(*second, 0xF3);
    REQUIRE(slot.ReplaceIf(first, left.credentials));
    CHECK(one->references.load() == 2);
    CHECK_FALSE(slot.ReplaceIf(second, right.credentials));
    // The caller still owns what was refused.
    Security::Release(right.credentials);

    const Snapshot third = slot.Take();
    CHECK(third.Get() == left.credentials);
    const Derived both = Security::Restrict(*third, 0xF3);
    REQUIRE(slot.ReplaceIf(third, both.credentials));
    const Snapshot final_state = slot.Take();
    CHECK(final_state.Get() == both.credentials);
    CHECK(final_state->permitted == 0x03);
    CHECK(final_state->base == 0x03);
    // The slot and `final_state` hold one each.
    CHECK(both.credentials->references.load() == 2);

    // An empty expectation never matches, and a slot with nothing in it matches nothing.
    CHECK_FALSE(slot.ReplaceIf(Snapshot(), nullptr));
    Security::Release(slot.Detach());
    CHECK(slot.Take().Get() == nullptr);
    CHECK_FALSE(slot.ReplaceIf(final_state, nullptr));
    CHECK(slot.Detach() == nullptr);
}

TEST_CASE("credentials: ProcessCredentials carries the file mask and the confined flag", "[security][credentials]")
{
    Security::Fields fields{};
    fields.user = 1000;
    fields.group_count = 2;
    fields.groups[0] = 7;
    fields.groups[1] = 8;
    fields.flags = User::CredentialSetId;
    fields.permitted = fields.base = User::RightTime;
    const Snapshot credentials(Security::Create(fields));
    const User::ProcessCredentials shown = Security::ToProcessCredentials(*credentials, 022);
    CHECK(shown.user == 1000);
    CHECK(shown.file_mask == 022);
    CHECK(shown.groups[1] == 8);
    CHECK(shown.groups[2] == 0);
    CHECK(shown.rights == User::RightTime);
    CHECK(shown.flags == User::CredentialSetId);
    CHECK(shown.view_count == 0);
}

TEST_CASE("derive: a plain Spawn shares uid 0's object and cuts a user's", "[security][derive]")
{
    const Derived kernel = Security::DeriveForSpawn(Security::Kernel);
    CHECK(kernel.credentials == &Security::Kernel);
    Security::Release(kernel.credentials);

    Model user;
    user.users = {1000, 1000, 1000};
    user.groups = {1000, 1000, 1000};
    user.permitted = user.base = ToSet(User::RightsAll);
    const Snapshot parent = Make(user);
    const Snapshot child(Security::DeriveForSpawn(*parent).credentials);
    CHECK((child->rights & (User::RightService | User::RightIdentity)) == 0);
    CHECK((child->permitted & (User::RightService | User::RightIdentity)) == 0);
    CHECK(child->rights == (User::RightsAll & ~(User::RightService | User::RightIdentity)));
    CHECK(parent->rights == User::RightsAll);
}

TEST_CASE("derive: SpawnWith asks for rights and identity", "[security][derive]")
{
    Security::SpawnChoice choice;
    choice.set_identity = true;
    choice.user = 1000;
    choice.group = 100;
    choice.group_count = 1;
    choice.groups[0] = 27;
    choice.set_rights = true;
    choice.rights = User::RightSeat | User::RightNetClient;

    // A login: uid 0 with everything makes a session.
    const Derived session = Security::Derive(Security::Kernel, choice);
    REQUIRE(session.credentials != nullptr);
    const Snapshot user(session.credentials);
    CHECK(user->user == 1000);
    CHECK(user->real_user == 1000);
    CHECK(user->saved_user == 1000);
    CHECK(user->saved_group == 100);
    CHECK(user->group_count == 1);
    CHECK(user->rights == (User::RightSeat | User::RightNetClient));
    CHECK(user->permitted == user->rights);
    CHECK(user->base == user->rights);

    // The session cannot make another identity, nor ask for a right it lacks.
    Security::SpawnChoice other = choice;
    other.user = 1001;
    const Derived again = Security::Derive(*user, other);
    CHECK(again.credentials == nullptr);
    CHECK(again.error == User::SyscallErrorNotPermitted);
    // Its own identity needs no right.
    const Snapshot itself(Security::Derive(*user, choice).credentials);
    CHECK(itself->user == 1000);
    Security::SpawnChoice narrower;
    narrower.set_rights = true;
    narrower.rights = User::RightSeat;
    const Snapshot cut(Security::Derive(*user, narrower).credentials);
    CHECK(cut->rights == User::RightSeat);
    CHECK(cut->user == 1000);
    narrower.rights = User::RightSeat | User::RightMount;
    CHECK(Security::Derive(*user, narrower).error == User::SyscallErrorNotPermitted);
    narrower.rights = 1ULL << 40;
    CHECK(Security::Derive(*user, narrower).error == User::SyscallErrorNotPermitted);
    choice.group_count = 5;
    CHECK(Security::Derive(Security::Kernel, choice).error == User::SyscallErrorInvalidArgument);
}

TEST_CASE("derive: setuid(getuid()) and seteuid keep to permitted and base", "[security][derive]")
{
    // A program started through a setuid bit of uid 0 by a user whose rights were Seat and Time.
    Model setuid;
    setuid.users = {1000, 0, 0};
    setuid.groups = {1000, 1000, 1000};
    setuid.permitted = ToSet(User::RightsAll);
    setuid.base = ToSet(User::RightSeat | User::RightTime);
    setuid.set_id = true;
    const Snapshot start = Make(setuid);
    CHECK(start->rights == User::RightsAll);

    const Snapshot dropped(Security::ChangeUserIds(*start, Keep, 1000, Keep).credentials);
    CHECK(dropped->rights == (User::RightSeat | User::RightTime));
    CHECK(dropped->permitted == User::RightsAll);
    const Snapshot back(Security::ChangeUserIds(*dropped, Keep, 0, Keep).credentials);
    CHECK(back->rights == User::RightsAll);

    // Restrict between the two cuts what comes back too.
    const Snapshot restricted(Security::Restrict(*dropped, User::RightSeat).credentials);
    const Snapshot returned(Security::ChangeUserIds(*restricted, Keep, 0, Keep).credentials);
    CHECK(returned->rights == User::RightSeat);
    CHECK(returned->permitted == User::RightSeat);
    CHECK(returned->base == User::RightSeat);

    // Giving uid 0 up for good makes permitted what base allows, and 0 is out of reach.
    const Snapshot gone(Security::ChangeUserIds(*start, 1000, 1000, 1000).credentials);
    CHECK(gone->permitted == (User::RightSeat | User::RightTime));
    CHECK(gone->rights == (User::RightSeat | User::RightTime));
    const Derived retry = Security::ChangeUserIds(*gone, Keep, 0, Keep);
    CHECK(retry.credentials == nullptr);
    CHECK(retry.error == User::SyscallErrorNotPermitted);
    CHECK(gone->flags == User::CredentialSetId);
}

TEST_CASE("derive: groups come out with a uid that was not the process's own", "[security][derive]")
{
    Model root;
    root.users = {0, 0, 0};
    root.groups = {0, 0, 0};
    root.supplementary = {5, 6};
    root.permitted = root.base = ToSet(User::RightsAll);
    const Snapshot start = Make(root);
    const Snapshot same_set(Security::ChangeUserIds(*start, 0, 0, 0).credentials);
    CHECK(same_set.Get() == start.Get());
    const Snapshot foreign(Security::ChangeUserIds(*start, 1000, 1000, 1000).credentials);
    CHECK(foreign->group_count == 0);
    CHECK(foreign->groups[0] == 0);
    const Snapshot group(Security::ChangeGroupIds(*start, 100, 100, 100).credentials);
    CHECK(group->group_count == 2);
    CHECK(group->real_group == 100);
    // Without Identity only the process's own ids.
    const Snapshot weak(Security::Restrict(*start, User::RightSeat).credentials);
    CHECK(Security::ChangeGroupIds(*weak, 100, Keep, Keep).error == User::SyscallErrorNotPermitted);
    CHECK(Security::ChangeUserIds(*weak, 1000, Keep, Keep).error == User::SyscallErrorNotPermitted);
}

TEST_CASE("derive T1: 100000 random SpawnWith and Spawn requests against the model", "[security][derive]")
{
    Random random(0x5EC0001);
    for (int round = 0; round < 100000; ++round)
    {
        const Model parent_model = random.RandomModel();
        const Snapshot parent = Make(parent_model);
        const Security::Fields before = Security::FieldsOf(*parent);
        const uint64_t rights_before = parent->rights;

        if (round % 4 == 0)
        {
            const Derived derived = Security::DeriveForSpawn(*parent);
            REQUIRE(derived.credentials != nullptr);
            const Snapshot child(derived.credentials);
            CHECK(Matches(ModelSpawn(parent_model), *child));
            CHECK((child->rights & ~parent->rights) == 0);
            CHECK((child->permitted & ~parent->permitted) == 0);
            CHECK((child->base & ~parent->base) == 0);
            if (parent->real_user != 0)
            {
                CHECK((child->permitted & (User::RightService | User::RightIdentity)) == 0);
                CHECK((child->rights & (User::RightService | User::RightIdentity)) == 0);
            }
            CheckInvariants(*child);
            continue;
        }

        const Security::SpawnChoice choice = random.Choice();
        const Outcome expected = ModelDerive(parent_model, choice);
        const Derived derived = Security::Derive(*parent, choice);
        Expect(derived, expected);
        const Snapshot child(derived.credentials);
        if (child)
        {
            CheckInvariants(*child);
            // I1: rights and permitted only shrink; base too, but for a new identity, whose base
            // is what its parent's rights allowed.
            CHECK((child->rights & ~parent->rights) == 0);
            CHECK((child->permitted & ~parent->permitted) == 0);
            bool new_groups = false;
            for (uint32_t group = 0; group < User::MaximumGroups; ++group)
            {
                new_groups = new_groups || child->groups[group] != parent->groups[group];
            }
            const bool new_identity = new_groups || child->user != parent->user ||
                                      child->real_user != parent->real_user ||
                                      child->saved_user != parent->saved_user ||
                                      child->group != parent->group ||
                                      child->real_group != parent->real_group ||
                                      child->saved_group != parent->saved_group ||
                                      child->group_count != parent->group_count;
            if (new_identity)
            {
                CHECK((parent->rights & User::RightIdentity) != 0);
                CHECK((child->base & ~parent->rights) == 0);
                CHECK((child->flags & User::CredentialSetId) == 0);
            }
            else
            {
                CHECK((child->base & ~parent->base) == 0);
            }
            if (!choice.set_rights && parent->real_user != 0)
            {
                CHECK((child->permitted & (User::RightService | User::RightIdentity)) == 0);
            }
        }
        // I4: building a child changed nothing of the parent.
        const Security::Fields after = Security::FieldsOf(*parent);
        REQUIRE(after.permitted == before.permitted);
        REQUIRE(after.base == before.base);
        REQUIRE(after.user == before.user);
        REQUIRE(after.saved_group == before.saved_group);
        REQUIRE(parent->rights == rights_before);
    }
}

TEST_CASE("derive T1: 100000 random sequences of SpawnWith, Spawn, WithBits, ChangeIds and Restrict", "[security][derive]")
{
    Random random(0x5EC0002);
    constexpr size_t Processes = 16;
    std::vector<Snapshot> processes;
    std::vector<Model> models;
    for (size_t index = 0; index < Processes; ++index)
    {
        if (index == 0)
        {
            processes.emplace_back(Security::Acquire(&Security::Kernel));
            models.push_back(ModelOf(Security::Kernel));
        }
        else
        {
            models.push_back(random.RandomModel());
            processes.push_back(Make(models.back()));
        }
    }

    for (int step = 0; step < 100000; ++step)
    {
        const size_t index = random.Below(Processes);
        // Rights only shrink, so without a fresh process now and then every one ends up without
        // Elevate or a uid 0, and the bits would never count.
        if (random.Below(40) == 0)
        {
            models[index] = random.RandomModel();
            processes[index] = Make(models[index]);
            continue;
        }
        const Credentials& current = *processes[index];
        const Model model = models[index];
        const size_t target = random.Below(Processes);
        Derived derived{};
        Outcome expected;
        bool replaces_self = false;
        bool is_restrict = false;
        bool is_change = false;
        bool is_bits = false;
        bool expected_reset = false;
        switch (random.Below(8))
        {
        case 0:
        {
            const Security::SpawnChoice choice = random.Choice();
            expected = ModelDerive(model, choice);
            derived = Security::Derive(current, choice);
            break;
        }
        case 6:
        case 7:
        {
            const Security::ProgramNode node = random.Node();
            const bool chosen = random.Below(4) == 0;
            const BitsOutcome bits = ModelBits(model, node, chosen);
            expected.model = bits.model;
            expected_reset = bits.reset;
            const Security::SetIdResult result = Security::WithBits(current, node, chosen);
            derived = result.derived;
            is_bits = true;
            CHECK(result.reset == expected_reset);
            break;
        }
        case 1:
            expected.model = ModelSpawn(model);
            derived = Security::DeriveForSpawn(current);
            break;
        case 2:
        case 3:
        {
            const bool groups = random.Below(2) == 0;
            const std::array<uint32_t, 3> asked = {random.IdOrKeep(), random.IdOrKeep(),
                                                   random.IdOrKeep()};
            expected = ModelChange(model, asked, groups);
            derived = groups ? Security::ChangeGroupIds(current, asked[0], asked[1], asked[2])
                             : Security::ChangeUserIds(current, asked[0], asked[1], asked[2]);
            replaces_self = true;
            is_change = true;
            break;
        }
        default:
        {
            const uint64_t mask = random.Rights();
            expected.model = ModelRestrict(model, mask);
            derived = Security::Restrict(current, mask);
            replaces_self = true;
            is_restrict = true;
            break;
        }
        }
        Expect(derived, expected);
        if (derived.credentials == nullptr)
        {
            continue;
        }
        Snapshot result(derived.credentials);
        CheckInvariants(*result);
        if (is_restrict)
        {
            CHECK((result->permitted & ~current.permitted) == 0);
            CHECK((result->base & ~current.base) == 0);
            CHECK((result->rights & ~current.rights) == 0);
        }
        if (is_bits)
        {
            CHECK(result->real_user == current.real_user);
            CHECK(result->real_group == current.real_group);
            CHECK(result->group_count == current.group_count);
            CHECK((result->flags & User::CredentialSetId) ==
                  ((current.flags & User::CredentialSetId) | (expected_reset ? User::CredentialSetId : 0)));
            // Only a child that became uid 0 may hold more than its caller's permitted.
            CHECK(((result->permitted & ~current.permitted) == 0 || result->user == 0));
        }
        if (is_change)
        {
            // The rights a process may hold never grow by changing its ids, and base stays.
            CHECK((result->permitted & ~current.permitted) == 0);
            CHECK(result->base == current.base);
            CHECK((result->rights & ~current.permitted) == 0);
            CHECK(result->flags == current.flags);
        }
        const size_t slot = replaces_self ? index : target;
        processes[slot] = std::move(result);
        models[slot] = expected.model;
    }
}

TEST_CASE("derive T1: readers of a snapshot while Restrict swaps it", "[security][derive][concurrency]")
{
    Model root;
    root.users = {1000, 1000, 1000};
    root.groups = {1000, 1000, 1000};
    root.permitted = root.base = ToSet(User::RightsAll);
    const Security::Fields original = ToFields(root);

    std::mutex lock;
    Security::Slot slot(Security::Create(original));
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> reads{0};
    std::atomic<uint64_t> bad{0};

    std::vector<std::thread> readers;
    for (int index = 0; index < 3; ++index)
    {
        readers.emplace_back(
            [&]
            {
                while (!stop.load())
                {
                    Snapshot taken;
                    {
                        const std::lock_guard guard(lock);
                        taken = slot.Take();
                    }
                    // The object is whole and still counted, whatever the writers do meanwhile.
                    if (taken->references.load() < 1 || taken->user != 1000 ||
                        taken->rights != Security::Effective(taken->permitted, taken->base, 1000) ||
                        (taken->rights & ~User::RightsAll) != 0)
                    {
                        bad.fetch_add(1);
                    }
                    reads.fetch_add(1);
                }
            });
    }

    std::vector<std::thread> writers;
    for (int index = 0; index < 2; ++index)
    {
        writers.emplace_back(
            [&, index]
            {
                std::mt19937_64 engine(index + 1);
                for (int round = 0; round < 20000; ++round)
                {
                    for (;;)
                    {
                        Snapshot basis;
                        {
                            const std::lock_guard guard(lock);
                            basis = slot.Take();
                        }
                        Snapshot next(round % 7 == 0
                                          ? Security::Create(original)
                                          : Security::Restrict(
                                                *basis, engine() | (1ULL << (engine() % 12)))
                                                .credentials);
                        bool swapped = false;
                        {
                            const std::lock_guard guard(lock);
                            swapped = slot.ReplaceIf(basis, next.Get());
                        }
                        if (swapped)
                        {
                            static_cast<void>(next.Detach());
                            break;
                        }
                        // `next` and `basis` end here, outside the lock.
                    }
                }
            });
    }
    for (std::thread& writer : writers)
    {
        writer.join();
    }
    stop.store(true);
    for (std::thread& reader : readers)
    {
        reader.join();
    }
    CHECK(bad.load() == 0);
    CHECK(reads.load() > 0);
    Security::Release(slot.Detach());
}

TEST_CASE("derive T1: two Restricts and a change of ids at once end in all three", "[security][derive][concurrency]")
{
    // Identity stays in every mask, so the id change is allowed whichever cut came first.
    constexpr uint64_t first_mask = User::RightIdentity | 0x0F0;
    constexpr uint64_t second_mask = User::RightIdentity | 0xF30;
    Model root;
    root.users = {0, 0, 0};
    root.groups = {0, 0, 0};
    root.supplementary = {5, 6};
    root.permitted = root.base = ToSet(User::RightsAll);
    const Security::Fields original = ToFields(root);

    for (int round = 0; round < 1500; ++round)
    {
        std::mutex lock;
        Security::Slot slot(Security::Create(original));
        std::atomic<int> ready{0};
        const auto change = [&](auto derive)
        {
            ready.fetch_add(1);
            while (ready.load() < 3)
            {
            }
            for (;;)
            {
                Snapshot basis;
                {
                    const std::lock_guard guard(lock);
                    basis = slot.Take();
                }
                Snapshot next(derive(*basis).credentials);
                bool swapped = false;
                {
                    const std::lock_guard guard(lock);
                    swapped = slot.ReplaceIf(basis, next.Get());
                }
                if (swapped)
                {
                    static_cast<void>(next.Detach());
                    return;
                }
            }
        };
        std::thread first(change, [&](const Credentials& from)
                          { return Security::Restrict(from, first_mask); });
        std::thread second(change, [&](const Credentials& from)
                           { return Security::Restrict(from, second_mask); });
        std::thread third(change,
                          [&](const Credentials& from)
                          { return Security::ChangeUserIds(from, User::KeepId, User::KeepId, 1000); });
        first.join();
        second.join();
        third.join();

        const Snapshot done = slot.Take();
        REQUIRE(done->permitted == (first_mask & second_mask));
        REQUIRE(done->base == (first_mask & second_mask));
        REQUIRE(done->rights == (first_mask & second_mask));
        REQUIRE(done->saved_user == 1000);
        REQUIRE(done->user == 0);
        Security::Release(slot.Detach());
    }
}

TEST_CASE("derive: KeepId is no user, group or supplementary group, with an identity asked or not", "[security][derive]")
{
    const Snapshot user = Make([]
                               {
                                   Model model;
                                   model.users = {1000, 1000, 1000};
                                   model.groups = {1000, 1000, 1000};
                                   model.permitted = model.base = ToSet(User::RightsAll);
                                   return model;
                               }());
    for (const Credentials* parent : {static_cast<const Credentials*>(&Security::Kernel), user.Get()})
    {
        for (const bool identity : {true, false})
        {
            Security::SpawnChoice valid;
            valid.set_identity = identity;
            valid.user = parent->user;
            valid.group = parent->group;

            const auto refused = [&](const Security::SpawnChoice& choice)
            {
                const Derived derived = Security::Derive(*parent, choice);
                const bool refusal = derived.credentials == nullptr &&
                                     derived.error == User::SyscallErrorInvalidArgument;
                Security::Release(derived.credentials);
                return refusal;
            };
            CHECK_FALSE(refused(valid));

            Security::SpawnChoice choice = valid;
            choice.user = User::KeepId;
            CHECK(refused(choice));
            choice = valid;
            choice.group = User::KeepId;
            CHECK(refused(choice));
            choice = valid;
            choice.group_count = 2;
            choice.groups[0] = 7;
            choice.groups[1] = User::KeepId;
            CHECK(refused(choice));
            // Only the groups the request counts are looked at.
            choice.group_count = 1;
            CHECK_FALSE(refused(choice));
            for (const uint32_t count : {5U, 6U, 0xFFFFFFFFU})
            {
                choice = valid;
                choice.group_count = count;
                CHECK(refused(choice));
            }
        }
    }
}

namespace
{

struct UserIdCase
{
    const char* name;
    std::array<uint32_t, 3> start; // real, effective, saved
    uint64_t permitted;
    uint64_t base;
    std::vector<uint32_t> groups;
    std::array<uint32_t, 3> call;  // SetUserIds' arguments
    bool allowed;
    std::array<uint32_t, 3> after; // real, effective, saved
    uint32_t groups_after;
    uint64_t permitted_after;
    uint64_t rights_after;
};

constexpr uint32_t KeepId = User::KeepId;
constexpr uint64_t All = User::RightsAll;
constexpr uint64_t Basic = User::RightSeat | User::RightTime; // 0x280
constexpr uint64_t NoIdentity = All & ~User::RightIdentity;

// From POSIX setuid, seteuid, setreuid and setresuid, as the C library will map them onto
// SetUserIds. Written out by hand: the sets in the expectations are the standard's, not the code's.
const UserIdCase UserIdCases[] = {
    // uid 0 with Identity
    {"root setuid(1000)", {0, 0, 0}, All, Basic, {5, 6}, {1000, 1000, 1000}, true,
     {1000, 1000, 1000}, 0, Basic, Basic},
    {"root seteuid(1000)", {0, 0, 0}, All, Basic, {5, 6}, {KeepId, 1000, KeepId}, true, {0, 1000, 0},
     0, All, Basic},
    {"root setreuid(KeepId, 1000)", {0, 0, 0}, All, Basic, {5, 6}, {KeepId, 1000, 1000}, true,
     {0, 1000, 1000}, 0, All, Basic},
    {"root setresuid(1000, 1001, 1002)", {0, 0, 0}, All, Basic, {5, 6}, {1000, 1001, 1002}, true,
     {1000, 1001, 1002}, 0, Basic, Basic},
    {"root setresuid(KeepId, KeepId, 1000)", {0, 0, 0}, All, Basic, {5, 6}, {KeepId, KeepId, 1000},
     true, {0, 0, 1000}, 0, All, All},
    {"root setuid(0) changes nothing", {0, 0, 0}, All, Basic, {5, 6}, {0, 0, 0}, true, {0, 0, 0}, 2,
     All, All},
    {"root with a saved 1000: seteuid(1000)", {0, 0, 1000}, All, Basic, {5}, {KeepId, 1000, KeepId},
     true, {0, 1000, 1000}, 1, All, Basic},
    {"root with a saved 1000: setresuid(KeepId, 1001, KeepId)", {0, 0, 1000}, All, Basic, {5},
     {KeepId, 1001, KeepId}, true, {0, 1001, 1000}, 0, All, Basic},
    {"root with a saved 1000 drops to it: the real uid leaves 0, the groups go", {0, 0, 1000}, All,
     Basic, {5}, {1000, 1000, 1000}, true, {1000, 1000, 1000}, 0, Basic, Basic},
    {"root seteuid(1000): 1000 is new to it, the groups go", {0, 0, 0}, All, Basic, {5, 6},
     {KeepId, 1000, KeepId}, true, {0, 1000, 0}, 0, All, Basic},
    {"root seteuid(0) again keeps them", {0, 1000, 0}, All, Basic, {5, 6}, {KeepId, 0, KeepId}, true,
     {0, 0, 0}, 2, All, All},
    // uid 0 without Identity: its own three only
    {"root without Identity cannot setuid(1000)", {0, 0, 0}, NoIdentity, NoIdentity, {}, {1000, 1000, 1000},
     false, {}, 0, 0, 0},
    {"root without Identity cannot seteuid(1000)", {0, 0, 0}, NoIdentity, NoIdentity, {},
     {KeepId, 1000, KeepId}, false, {}, 0, 0, 0},
    {"root without Identity: setuid(0) is no change", {0, 0, 0}, NoIdentity, NoIdentity, {}, {0, 0, 0},
     true, {0, 0, 0}, 0, NoIdentity, NoIdentity},
    {"root without Identity with a saved 1000 may use it", {0, 0, 1000}, NoIdentity, NoIdentity, {},
     {KeepId, 1000, KeepId}, true, {0, 1000, 1000}, 0, NoIdentity, NoIdentity},
    {"root without Identity cannot take a third uid", {0, 0, 1000}, NoIdentity, NoIdentity, {},
     {KeepId, 1001, KeepId}, false, {}, 0, 0, 0},
    // A program started by a setuid bit of uid 0 for the user 1000, with Seat and Time as base
    {"set-id seteuid(getuid())", {1000, 0, 0}, All, Basic, {100}, {KeepId, 1000, KeepId}, true,
     {1000, 1000, 0}, 1, All, Basic},
    {"set-id setuid(getuid()): real 1000, effective 0, saved 0 keep the groups", {1000, 0, 0}, All, Basic, {100}, {1000, 1000, 1000}, true,
     {1000, 1000, 1000}, 1, Basic, Basic},
    {"set-id setresuid(0, 0, 0)", {1000, 0, 0}, All, Basic, {100}, {0, 0, 0}, true, {0, 0, 0}, 1,
     All, All},
    {"set-id setresuid(1001, KeepId, KeepId)", {1000, 0, 0}, All, Basic, {100}, {1001, KeepId, KeepId},
     true, {1001, 0, 0}, 0, All, All},
    {"set-id with the effective uid dropped may take it back", {1000, 1000, 0}, All, Basic, {100},
     {KeepId, 0, KeepId}, true, {1000, 0, 0}, 1, All, All},
    {"set-id with the effective uid dropped may even setresuid(0, 0, 0)", {1000, 1000, 0}, All,
     Basic, {100}, {0, 0, 0}, true, {0, 0, 0}, 1, All, All},
    // Dropped for good
    {"after setuid(getuid()) seteuid(0) is refused", {1000, 1000, 1000}, Basic, Basic, {100},
     {KeepId, 0, KeepId}, false, {}, 0, 0, 0},
    {"after setuid(getuid()) setresuid(0, KeepId, KeepId) is refused", {1000, 1000, 1000}, Basic,
     Basic, {100}, {0, KeepId, KeepId}, false, {}, 0, 0, 0},
    {"after setuid(getuid()) saved 0 is refused", {1000, 1000, 1000}, Basic, Basic, {100},
     {KeepId, KeepId, 0}, false, {}, 0, 0, 0},
    {"after setuid(getuid()) setuid(1000) changes nothing", {1000, 1000, 1000}, Basic, Basic, {100},
     {1000, 1000, 1000}, true, {1000, 1000, 1000}, 1, Basic, Basic},
    {"a user cannot setuid to another user", {1000, 1000, 1000}, Basic, Basic, {100},
     {1001, 1001, 1001}, false, {}, 0, 0, 0},
    {"a user may swap its real and effective uids", {1000, 1001, 1001}, Basic, Basic, {100},
     {1001, 1000, KeepId}, true, {1001, 1000, 1001}, 1, Basic, Basic},
};

struct GroupIdCase
{
    const char* name;
    std::array<uint32_t, 3> users; // real, effective, saved
    uint64_t permitted;
    std::array<uint32_t, 3> start; // real, effective, saved group
    std::array<uint32_t, 3> call;
    bool allowed;
    std::array<uint32_t, 3> after;
};

const GroupIdCase GroupIdCases[] = {
    {"root setgid(100)", {0, 0, 0}, All, {0, 0, 0}, {100, 100, 100}, true, {100, 100, 100}},
    {"root setegid(100)", {0, 0, 0}, All, {0, 0, 0}, {KeepId, 100, KeepId}, true, {0, 100, 0}},
    {"root without Identity cannot setgid(100)", {0, 0, 0}, NoIdentity, {0, 0, 0}, {100, 100, 100},
     false, {}},
    {"set-id root program may setgid(500)", {1000, 0, 0}, All, {100, 100, 100}, {500, 500, 500}, true,
     {500, 500, 500}},
    {"a user may take its saved gid", {1000, 1000, 1000}, Basic, {100, 100, 200}, {KeepId, 200, KeepId},
     true, {100, 200, 200}},
    {"a user cannot take a third gid", {1000, 1000, 1000}, Basic, {100, 100, 200}, {300, 300, 300},
     false, {}},
    {"a user may swap real and saved gids", {1000, 1000, 1000}, Basic, {100, 100, 200},
     {200, KeepId, 100}, true, {200, 100, 100}},
    {"effective uid 0 matters, not the real one", {0, 1000, 0}, Basic, {100, 100, 100}, {500, 500, 500},
     false, {}},
};

} // namespace

TEST_CASE("derive T1: the uid calls follow POSIX's sequences", "[security][derive]")
{
    for (const UserIdCase& row : UserIdCases)
    {
        INFO(row.name);
        Model model;
        model.users = row.start;
        model.groups = {100, 100, 100};
        model.supplementary = row.groups;
        model.permitted = ToSet(row.permitted);
        model.base = ToSet(row.base);
        model.set_id = row.start[0] != row.start[1];
        const Snapshot start = Make(model);
        const Derived derived =
            Security::ChangeUserIds(*start, row.call[0], row.call[1], row.call[2]);
        const Snapshot after(derived.credentials);
        if (!row.allowed)
        {
            CHECK(after.Get() == nullptr);
            CHECK(derived.error == User::SyscallErrorNotPermitted);
            continue;
        }
        REQUIRE(after.Get() != nullptr);
        CHECK(after->real_user == row.after[0]);
        CHECK(after->user == row.after[1]);
        CHECK(after->saved_user == row.after[2]);
        CHECK(after->group_count == row.groups_after);
        CHECK(after->permitted == row.permitted_after);
        CHECK(after->base == row.base);
        CHECK(after->rights == row.rights_after);
        // The ids of the group are not touched.
        CHECK(after->group == 100);
        CHECK(after->flags == (model.set_id ? User::CredentialSetId : 0U));
    }
}

TEST_CASE("derive T1: the gid calls follow POSIX's sequences", "[security][derive]")
{
    for (const GroupIdCase& row : GroupIdCases)
    {
        INFO(row.name);
        Model model;
        model.users = row.users;
        model.groups = row.start;
        model.supplementary = {7, 8};
        model.permitted = ToSet(row.permitted);
        model.base = ToSet(row.permitted);
        const Snapshot start = Make(model);
        const Derived derived =
            Security::ChangeGroupIds(*start, row.call[0], row.call[1], row.call[2]);
        const Snapshot after(derived.credentials);
        if (!row.allowed)
        {
            CHECK(after.Get() == nullptr);
            CHECK(derived.error == User::SyscallErrorNotPermitted);
            continue;
        }
        REQUIRE(after.Get() != nullptr);
        CHECK(after->real_group == row.after[0]);
        CHECK(after->group == row.after[1]);
        CHECK(after->saved_group == row.after[2]);
        CHECK(after->group_count == 2);
        CHECK(after->real_user == row.users[0]);
        CHECK(after->user == row.users[1]);
    }
}

TEST_CASE("derive D13: the kernel's object as the parent of every function", "[security][derive]")
{
    const Security::Fields before = Security::FieldsOf(Security::Kernel);

    const Derived spawn = Security::DeriveForSpawn(Security::Kernel);
    CHECK(spawn.credentials == &Security::Kernel);

    // Nothing asked: uid 0 with every right and no view stays so.
    const auto same_as_kernel = [](const Credentials& credentials)
    {
        CHECK(credentials.user == 0);
        CHECK(credentials.real_user == 0);
        CHECK(credentials.saved_user == 0);
        CHECK(credentials.group == 0);
        CHECK(credentials.group_count == 0);
        CHECK(credentials.flags == 0);
        CHECK(credentials.permitted == User::RightsAll);
        CHECK(credentials.base == User::RightsAll);
        CHECK(credentials.rights == User::RightsAll);
        CHECK(credentials.view == nullptr);
    };
    {
        const Snapshot child(Security::Derive(Security::Kernel, {}).credentials);
        REQUIRE(child);
        same_as_kernel(*child);
    }
    {
        Security::SpawnChoice choice;
        choice.set_rights = true;
        choice.rights = User::RightsAll;
        choice.set_identity = true;
        const Snapshot child(Security::Derive(Security::Kernel, choice).credentials);
        REQUIRE(child);
        same_as_kernel(*child);
    }
    {
        const Snapshot unchanged(
            Security::ChangeUserIds(Security::Kernel, User::KeepId, User::KeepId, User::KeepId)
                .credentials);
        CHECK(unchanged.Get() == &Security::Kernel);
        const Snapshot zeros(Security::ChangeUserIds(Security::Kernel, 0, 0, 0).credentials);
        CHECK(zeros.Get() == &Security::Kernel);
        const Snapshot groups(Security::ChangeGroupIds(Security::Kernel, 0, 0, 0).credentials);
        CHECK(groups.Get() == &Security::Kernel);
        const Snapshot all(Security::Restrict(Security::Kernel, User::RightsAll).credentials);
        CHECK(all.Get() == &Security::Kernel);
    }
    {
        // It may do everything uid 0 with Identity may.
        const Snapshot other(
            Security::ChangeUserIds(Security::Kernel, 1000, 1000, 1000).credentials);
        REQUIRE(other);
        CHECK(other->user == 1000);
        const Snapshot cut(Security::Restrict(Security::Kernel, User::RightSeat).credentials);
        REQUIRE(cut);
        CHECK(cut->rights == User::RightSeat);
    }

    const Security::Fields after = Security::FieldsOf(Security::Kernel);
    CHECK(after.user == before.user);
    CHECK(after.permitted == before.permitted);
    CHECK(after.base == before.base);
    CHECK(Security::Kernel.rights == User::RightsAll);
}

namespace
{

const Security::View* ViewOf(std::initializer_list<std::pair<const char*, uint32_t>> entries)
{
    std::vector<Security::ViewPath> paths;
    for (const auto& [path, access] : entries)
    {
        paths.push_back({path, static_cast<uint32_t>(strlen(path)), access});
    }
    return Security::MakeView(paths.data(), static_cast<uint32_t>(paths.size()));
}

Snapshot WithView(const Security::View* view)
{
    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group = fields.real_group = fields.saved_group = 1000;
    fields.permitted = fields.base = User::RightsAll;
    fields.view = view;
    return Snapshot(Security::Create(fields));
}

} // namespace

TEST_CASE("derive: a chosen view must be within the parent's, none chosen inherits it",
          "[security][derive][view]")
{
    const Security::View* wide = ViewOf({{"/a", User::ViewRead | User::ViewWrite}, {"/b", User::ViewRead}});
    const Security::View* narrow = ViewOf({{"/a/x", User::ViewRead}});
    const Security::View* beyond = ViewOf({{"/a", User::ViewRead | User::ViewExecute}});
    const Security::View* elsewhere = ViewOf({{"/c", User::ViewRead}});
    REQUIRE((wide != nullptr && narrow != nullptr && beyond != nullptr && elsewhere != nullptr));
    const Snapshot parent = WithView(wide);
    Security::Release(wide);
    const uint64_t views = Security::LiveViewCount();

    auto choose = [](const Security::View* view) {
        Security::SpawnChoice choice;
        choice.set_view = true;
        choice.view = view;
        return choice;
    };

    const Derived inherited = Security::Derive(*parent, Security::SpawnChoice{});
    REQUIRE(inherited.credentials != nullptr);
    CHECK(inherited.credentials->view == parent->view);
    CHECK(Security::SameIds(*parent, *inherited.credentials));
    const Derived plain = Security::DeriveForSpawn(*parent);
    CHECK(plain.credentials->view == parent->view);

    const Derived within = Security::Derive(*parent, choose(narrow));
    REQUIRE(within.credentials != nullptr);
    CHECK(within.credentials->view == narrow);
    CHECK_FALSE(Security::SameIds(*parent, *within.credentials));
    CHECK(narrow->references.load() == 2);

    const Derived same = Security::Derive(*parent, choose(parent->view));
    REQUIRE(same.credentials != nullptr);
    CHECK(Security::SameIds(*parent, *same.credentials));

    for (const Security::View* refused : {beyond, elsewhere, static_cast<const Security::View*>(nullptr)})
    {
        const Derived result = Security::Derive(*parent, choose(refused));
        CHECK(result.credentials == nullptr);
        CHECK(result.error == User::SyscallErrorNotPermitted);
    }
    CHECK(Security::LiveViewCount() == views);

    // An unconfined parent may confine its child, and a null view leaves it unconfined.
    const Snapshot open = WithView(nullptr);
    const Derived confined = Security::Derive(*open, choose(elsewhere));
    REQUIRE(confined.credentials != nullptr);
    CHECK(confined.credentials->view == elsewhere);
    const Derived none = Security::Derive(*open, choose(nullptr));
    REQUIRE(none.credentials != nullptr);
    CHECK(none.credentials->view == nullptr);

    // A confined caller's set-id bits never count.
    const Security::ProgramNode setuid{User::ModeRegular | 04755, 0, 0, true};
    CHECK(Security::BitsCount(*open, setuid, false));
    CHECK_FALSE(Security::BitsCount(*parent, setuid, false));

    for (const Derived& each : {inherited, plain, within, same, confined, none})
    {
        Security::Release(each.credentials);
    }
    Security::Release(narrow);
    Security::Release(beyond);
    Security::Release(elsewhere);
}
