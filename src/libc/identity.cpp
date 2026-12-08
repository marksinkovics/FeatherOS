#include "libc/identity.h"

namespace FeatherOS::LibC
{

bool ProgramIsSetId(const User::ProgramArguments* arguments)
{
    return arguments != nullptr && (arguments->flags & User::ProgramSetId) != 0;
}

int CopyGroups(const User::ProcessCredentials& credentials, int size, uint32_t* list)
{
    const uint32_t count = credentials.group_count < User::MaximumGroups ? credentials.group_count
                                                                         : User::MaximumGroups;
    if (size == 0)
    {
        return static_cast<int>(count);
    }
    if (size < 0 || static_cast<uint32_t>(size) < count)
    {
        return -1;
    }
    for (uint32_t index = 0; index < count; ++index)
    {
        list[index] = credentials.groups[index];
    }
    return static_cast<int>(count);
}

bool PosixSetArguments(uint32_t id, uint64_t* real)
{
    if (id == User::KeepId)
    {
        return false;
    }
    *real = User::SetIdsPosix | id;
    return true;
}

} // namespace FeatherOS::LibC
