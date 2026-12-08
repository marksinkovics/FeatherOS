#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mount.h>

using FeatherOS::LibC::Check;

namespace
{

bool ParseOwner(const char* data, uint32_t* owner)
{
    constexpr char Prefix[] = "owner=";
    for (size_t index = 0; Prefix[index] != '\0'; ++index)
    {
        if (data[index] != Prefix[index])
        {
            return false;
        }
    }
    const char* digits = data + sizeof(Prefix) - 1;
    uint64_t value = 0;
    if (*digits == '\0')
    {
        return false;
    }
    for (; *digits != '\0'; ++digits)
    {
        if (*digits < '0' || *digits > '9')
        {
            return false;
        }
        value = value * 10 + static_cast<uint64_t>(*digits - '0');
        if (value > 0xFFFFFFFEU)
        {
            return false;
        }
    }
    *owner = static_cast<uint32_t>(value);
    return true;
}

} // namespace

int mount(const char* source, const char* target, const char* filesystemtype,
          unsigned long mountflags, const void* data)
{
    constexpr unsigned long Known = MS_RDONLY | MS_REMOUNT | MS_NOEXEC | MS_SETUID;
    const bool remount = (mountflags & MS_REMOUNT) != 0;
    uint32_t owner = 0;
    const bool owned = data != nullptr;
    if (target == nullptr || (mountflags & ~Known) != 0 ||
        (owned && !ParseOwner(static_cast<const char*>(data), &owner)) ||
        (!remount && (source == nullptr || filesystemtype == nullptr)))
    {
        errno = EINVAL;
        return -1;
    }
    uint64_t flags = (mountflags & MS_RDONLY) != 0 ? FeatherOS::User::MountReadOnly : 0;
    flags |= (mountflags & MS_NOEXEC) != 0 ? FeatherOS::User::MountNoExecute : 0;
    flags |= (mountflags & MS_SETUID) != 0 ? FeatherOS::User::MountSetuid : 0;
    flags |= owned ? FeatherOS::User::MountOwner : 0;
    if (remount)
    {
        flags |= FeatherOS::User::MountRemount;
    }
    return Check<int>(FeatherOS::User::Mount(source, target, filesystemtype, flags, owner));
}

int umount(const char* target)
{
    if (target == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::Unmount(target));
}
