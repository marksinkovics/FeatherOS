#include "libc/file_mode.h"

#include "user/syscall_abi.h"

namespace FeatherOS::LibC
{

namespace
{

constexpr uint32_t PermissionBits = 07777;

} // namespace

uint64_t OpenModeArgument(bool creating, uint32_t mode)
{
    return creating ? User::ModeGiven | (mode & PermissionBits) : 0;
}

uint64_t CreateFlags(bool creating, bool exclusive)
{
    if (!creating)
    {
        return 0;
    }
    return exclusive ? User::OpenCreate | User::OpenExclusive : User::OpenCreate;
}

uint64_t DirectoryModeArgument(uint32_t mode)
{
    return User::ModeGiven | (mode & PermissionBits);
}

uint64_t ChangeModeArgument(uint32_t mode)
{
    return mode & PermissionBits;
}

uint64_t FileMaskArgument(uint32_t mask)
{
    return mask & 0777;
}

} // namespace FeatherOS::LibC
