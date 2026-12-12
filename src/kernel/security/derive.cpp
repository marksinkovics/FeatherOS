#include "kernel/security/derive.h"

namespace FeatherOS::Security
{

namespace
{

constexpr uint64_t NotInherited = User::RightService | User::RightIdentity;
constexpr uint32_t SetUserBit = 04000;
constexpr uint32_t SetGroupBit = 02000;
constexpr uint32_t OwnerExecute = 0100;
constexpr uint32_t GroupExecute = 0010;

Derived Failure(uint64_t error)
{
    return {nullptr, error};
}

Derived Make(const Fields& fields)
{
    const Credentials* credentials = Create(fields);
    if (credentials == nullptr)
    {
        return Failure(User::SyscallErrorNoMemory);
    }
    return {credentials, 0};
}

Derived Share(const Credentials& credentials)
{
    return {Acquire(&credentials), 0};
}

bool MayChangeAllIds(const Credentials& current)
{
    return current.user == 0 && Has(current, User::RightIdentity);
}

bool OneOf(uint32_t id, uint32_t first, uint32_t second, uint32_t third)
{
    return id == first || id == second || id == third;
}

uint32_t Pick(uint32_t requested, uint32_t current)
{
    return requested == User::KeepId ? current : requested;
}

bool SameIdentity(const Credentials& parent, const SpawnChoice& choice)
{
    if (parent.user != choice.user || parent.real_user != choice.user ||
        parent.saved_user != choice.user || parent.group != choice.group ||
        parent.real_group != choice.group || parent.saved_group != choice.group ||
        parent.group_count != choice.group_count)
    {
        return false;
    }
    for (uint32_t index = 0; index < choice.group_count; ++index)
    {
        if (parent.groups[index] != choice.groups[index])
        {
            return false;
        }
    }
    return true;
}

bool SetsUser(const ProgramNode& node)
{
    return (node.mode & SetUserBit) != 0 && (node.mode & OwnerExecute) != 0;
}

bool SetsGroup(const ProgramNode& node)
{
    return (node.mode & SetGroupBit) != 0 && (node.mode & GroupExecute) != 0;
}

} // namespace

Derived DeriveForSpawn(const Credentials& parent)
{
    if (parent.real_user == 0 ||
        ((parent.rights | parent.permitted | parent.base) & NotInherited) == 0)
    {
        return Share(parent);
    }
    Fields fields = FieldsOf(parent);
    fields.permitted &= ~NotInherited;
    fields.base &= ~NotInherited;
    return Make(fields);
}

Derived DeriveForChild(const Credentials& parent, const SpawnChoice* choice)
{
    return choice != nullptr ? Derive(parent, *choice) : DeriveForSpawn(parent);
}

Derived Derive(const Credentials& parent, const SpawnChoice& choice)
{
    // KeepId means "keep" to the id calls, so it is no id here; a request is checked whole, with
    // its identity flag or without.
    bool valid = choice.group_count <= User::MaximumGroups && choice.user != User::KeepId &&
                 choice.group != User::KeepId;
    for (uint32_t index = 0; valid && index < choice.group_count; ++index)
    {
        valid = choice.groups[index] != User::KeepId;
    }
    if (!valid)
    {
        return Failure(User::SyscallErrorInvalidArgument);
    }
    if (choice.set_rights && (choice.rights & ~parent.rights) != 0)
    {
        return Failure(User::SyscallErrorNotPermitted);
    }
    if (choice.set_view && !ViewWithin(choice.view, parent.view))
    {
        return Failure(User::SyscallErrorNotPermitted);
    }

    // A parent with a real uid other than 0 passes Service and Identity only to a child that asks
    // for them (D14).
    uint64_t mask = choice.set_rights ? choice.rights : ~0ULL;
    if (!choice.set_rights && (parent.real_user != 0 || (choice.set_identity && choice.user != 0)))
    {
        mask &= ~NotInherited;
    }

    Fields fields = FieldsOf(parent);
    if (choice.set_view)
    {
        fields.view = choice.view;
    }
    if (choice.set_identity && !SameIdentity(parent, choice))
    {
        if (!Has(parent, User::RightIdentity))
        {
            return Failure(User::SyscallErrorNotPermitted);
        }
        fields.user = fields.real_user = fields.saved_user = choice.user;
        fields.group = fields.real_group = fields.saved_group = choice.group;
        fields.group_count = choice.group_count;
        for (uint32_t index = 0; index < User::MaximumGroups; ++index)
        {
            fields.groups[index] = index < choice.group_count ? choice.groups[index] : 0;
        }
        fields.flags &= ~User::CredentialSetId;
        fields.permitted = parent.rights & mask;
        fields.base = fields.permitted;
    }
    else
    {
        fields.permitted &= mask;
        fields.base &= mask;
    }
    return Make(fields);
}

bool BitsCount(const Credentials& child, const ProgramNode& node, bool chosen)
{
    return (node.mode & User::ModeTypeMask) == User::ModeRegular && node.set_id_volume &&
           (SetsUser(node) || SetsGroup(node)) && Has(child, User::RightElevate) &&
           child.view == nullptr && !chosen;
}

SetIdResult WithBits(const Credentials& child, const ProgramNode& node, bool chosen)
{
    if (!BitsCount(child, node, chosen))
    {
        return {Share(child), false};
    }
    Fields fields = FieldsOf(child);
    if (SetsUser(node))
    {
        fields.user = fields.saved_user = node.owner;
    }
    if (SetsGroup(node))
    {
        fields.group = fields.saved_group = node.group;
    }
    if (child.user != 0 && fields.user == 0)
    {
        fields.permitted = User::RightsAll;
        fields.base = child.rights;
    }
    else if (fields.real_user != 0 && fields.user != 0 && fields.saved_user != 0)
    {
        fields.permitted &= fields.base;
    }
    const bool reset = fields.real_user != fields.user || fields.real_group != fields.group;
    if (reset)
    {
        fields.flags |= User::CredentialSetId;
    }
    const bool unchanged = fields.user == child.user && fields.saved_user == child.saved_user &&
                           fields.group == child.group && fields.saved_group == child.saved_group &&
                           fields.permitted == child.permitted && fields.base == child.base &&
                           fields.flags == child.flags;
    return {unchanged ? Share(child) : Make(fields), reset};
}

bool SameIds(const Credentials& first, const Credentials& second)
{
    if (first.user != second.user || first.real_user != second.real_user ||
        first.saved_user != second.saved_user || first.group != second.group ||
        first.real_group != second.real_group || first.saved_group != second.saved_group ||
        first.group_count != second.group_count || first.view != second.view)
    {
        return false;
    }
    for (uint32_t index = 0; index < first.group_count; ++index)
    {
        if (first.groups[index] != second.groups[index])
        {
            return false;
        }
    }
    return true;
}

Derived ChangeUserIds(const Credentials& current, uint32_t real, uint32_t effective, uint32_t saved)
{
    const uint32_t ids[3] = {Pick(real, current.real_user), Pick(effective, current.user),
                             Pick(saved, current.saved_user)};
    if (ids[0] == current.real_user && ids[1] == current.user && ids[2] == current.saved_user)
    {
        return Share(current);
    }
    const bool privileged = MayChangeAllIds(current);
    bool foreign = false;
    for (const uint32_t id : ids)
    {
        if (!OneOf(id, current.real_user, current.user, current.saved_user))
        {
            foreign = true;
        }
    }
    if (foreign && !privileged)
    {
        return Failure(User::SyscallErrorNotPermitted);
    }

    Fields fields = FieldsOf(current);
    fields.real_user = ids[0];
    fields.user = ids[1];
    fields.saved_user = ids[2];
    // Also when the real uid leaves 0: root's groups must not outlive it, even for a uid the
    // process saved. A set-id program (real uid not 0) dropping its 0 keeps its user's groups.
    if (foreign || (current.real_user == 0 && ids[0] != 0))
    {
        fields.group_count = 0;
        for (uint32_t& group : fields.groups)
        {
            group = 0;
        }
    }
    if (ids[0] != 0 && ids[1] != 0 && ids[2] != 0)
    {
        fields.permitted &= fields.base;
    }
    return Make(fields);
}

Derived ChangeGroupIds(const Credentials& current, uint32_t real, uint32_t effective,
                       uint32_t saved)
{
    const uint32_t ids[3] = {Pick(real, current.real_group), Pick(effective, current.group),
                             Pick(saved, current.saved_group)};
    if (ids[0] == current.real_group && ids[1] == current.group && ids[2] == current.saved_group)
    {
        return Share(current);
    }
    const bool privileged = MayChangeAllIds(current);
    if (!privileged)
    {
        for (const uint32_t id : ids)
        {
            if (!OneOf(id, current.real_group, current.group, current.saved_group))
            {
                return Failure(User::SyscallErrorNotPermitted);
            }
        }
    }
    Fields fields = FieldsOf(current);
    fields.real_group = ids[0];
    fields.group = ids[1];
    fields.saved_group = ids[2];
    return Make(fields);
}

Derived SetUserId(const Credentials& current, uint32_t id)
{
    return MayChangeAllIds(current) ? ChangeUserIds(current, id, id, id)
                                    : ChangeUserIds(current, User::KeepId, id, User::KeepId);
}

Derived SetGroupId(const Credentials& current, uint32_t id)
{
    return MayChangeAllIds(current) ? ChangeGroupIds(current, id, id, id)
                                    : ChangeGroupIds(current, User::KeepId, id, User::KeepId);
}

Derived Restrict(const Credentials& current, uint64_t mask)
{
    if ((current.permitted & ~mask) == 0 && (current.base & ~mask) == 0)
    {
        return Share(current);
    }
    Fields fields = FieldsOf(current);
    fields.permitted &= mask;
    fields.base &= mask;
    return Make(fields);
}

} // namespace FeatherOS::Security
