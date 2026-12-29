#include "libc/file_mode.h"

#include "user/syscall_abi.h"

#include <fcntl.h>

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

bool DuplicateThreeFlags(int source, int target, int flags, uint64_t* kernel_flags)
{
    if (source == target || target < 0 || (flags & ~O_CLOEXEC) != 0)
    {
        return false;
    }
    *kernel_flags =
        User::DuplicateExact | ((flags & O_CLOEXEC) != 0 ? User::DuplicateCloseOnExec : 0);
    return true;
}

bool OwnerAtFlags(int flags, bool* no_follow)
{
    if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0)
    {
        return false;
    }
    *no_follow = (flags & AT_SYMLINK_NOFOLLOW) != 0;
    return true;
}

long PreferredBlockSize(uint32_t mode)
{
    const uint32_t type = mode & User::ModeTypeMask;
    return type == User::ModeRegular || type == User::ModeBlockDevice ? 65536 : 4096;
}

} // namespace FeatherOS::LibC
