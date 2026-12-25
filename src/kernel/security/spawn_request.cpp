#include "kernel/security/spawn_request.h"

namespace FeatherOS::Security
{

namespace
{

constexpr uint64_t SpawnFlagBits =
    User::SpawnBackground | User::SpawnSessionLeader | User::SpawnSetGroup | User::SpawnTraced;
constexpr uint64_t RequestFlagBits = User::SpawnSetIdentity | User::SpawnSetRights |
                                     User::SpawnSetView | User::SpawnLimitDescriptors |
                                     User::SpawnSetDirectory;
constexpr uint32_t FileMaskBits = 0777;
constexpr uint64_t LowMask = (1ULL << User::SpawnGroupShift) - 1;

bool Zero(const uint32_t* values, uint32_t count)
{
    for (uint32_t index = 0; index < count; ++index)
    {
        if (values[index] != 0)
        {
            return false;
        }
    }
    return true;
}

} // namespace

uint64_t ParseSpawnRequest(const User::SpawnRequest& request, SpawnWithRequest* parsed)
{
    const uint64_t low = request.flags & LowMask;
    const bool identity = (request.flags & User::SpawnSetIdentity) != 0;
    const bool rights = (request.flags & User::SpawnSetRights) != 0;
    const bool descriptors = (request.flags & User::SpawnLimitDescriptors) != 0;
    const bool directory = (request.flags & User::SpawnSetDirectory) != 0;
    const bool view = (low & User::SpawnSetView) != 0;

    // The group is the high half, and only a flag gives it a meaning, as for Spawn.
    bool valid = (low & ~(SpawnFlagBits | RequestFlagBits)) == 0 &&
                 ((low & User::SpawnSetGroup) != 0 || (request.flags & ~LowMask) == 0);
    valid = valid && (view ? request.view != 0 && request.view_count >= 1 &&
                                 request.view_count <= User::MaximumViewEntries
                           : request.view == 0 && request.view_count == 0);
    if (identity)
    {
        valid =
            valid && request.group_count <= User::MaximumGroups &&
            request.file_mask <= FileMaskBits &&
            Zero(request.groups + request.group_count, User::MaximumGroups - request.group_count);
    }
    else
    {
        valid = valid && request.user == 0 && request.group == 0 && request.group_count == 0 &&
                request.file_mask == 0 && Zero(request.groups, User::MaximumGroups);
    }
    valid = valid && (rights ? (request.rights & ~User::RightsAll) == 0 : request.rights == 0);
    valid = valid && (descriptors ? request.descriptors <= User::MaximumDescriptorLimit
                                  : request.descriptors == 0);
    valid = valid && (directory ? request.working_directory != 0 : request.working_directory == 0);
    valid = valid && request.page_limit <= User::MaximumPageLimit && request.reserved == 0;
    if (!valid)
    {
        return User::SyscallErrorInvalidArgument;
    }

    SpawnWithRequest result;
    result.spawn_flags = (low & SpawnFlagBits) | (request.flags & ~LowMask);
    result.choice.set_identity = identity;
    if (identity)
    {
        result.choice.user = request.user;
        result.choice.group = request.group;
        result.choice.group_count = request.group_count;
        for (uint32_t index = 0; index < User::MaximumGroups; ++index)
        {
            result.choice.groups[index] = request.groups[index];
        }
        result.set_file_mask = true;
        result.file_mask = request.file_mask;
    }
    result.choice.set_rights = rights;
    result.choice.rights = request.rights;
    result.choice.set_view = view;
    result.view = request.view;
    result.view_count = request.view_count;
    result.limit_descriptors = descriptors;
    result.descriptors = request.descriptors;
    result.set_directory = directory;
    result.directory = request.working_directory;
    result.page_limit = request.page_limit;
    *parsed = result;
    return 0;
}

uint64_t CheckPageLimit(const Credentials& credentials, uint64_t page_limit)
{
    return page_limit <= User::DefaultPageLimit || Has(credentials, User::RightIdentity) ||
                   Has(credentials, User::RightPages)
               ? 0
               : User::SyscallErrorNotPermitted;
}

uint64_t ChildLimitCeiling(const Credentials& credentials)
{
    return Has(credentials, User::RightIdentity) ? User::MaximumChildLimit
                                                 : User::DefaultChildLimit;
}

uint64_t EffectiveChildLimit(uint64_t cap, const Credentials& credentials)
{
    const uint64_t ceiling = ChildLimitCeiling(credentials);
    return cap < ceiling ? cap : ceiling;
}

uint64_t CheckChildLimits(const Credentials& credentials, const User::ResourceLimits& requested)
{
    if (requested.current > requested.maximum)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t ceiling = ChildLimitCeiling(credentials);
    if (requested.current > ceiling || requested.maximum > ceiling)
    {
        return User::SyscallErrorNotPermitted;
    }
    return 0;
}

} // namespace FeatherOS::Security
