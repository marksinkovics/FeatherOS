#include "libc/identity.h"
#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <featheros.h>
#include <featheros/security.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

using FeatherOS::LibC::Check;
using FeatherOS::User::KeepId;
using FeatherOS::User::ProcessCredentials;

namespace
{

// A failed read, which a live process does not see, gives an id no account has and no rights, so a
// getter's caller does not take it for uid 0.
bool ReadOwn(ProcessCredentials* credentials)
{
    *credentials = {};
    if (!FeatherOS::User::IsSyscallError(FeatherOS::User::ReadCredentials(credentials)))
    {
        return true;
    }
    credentials->user = credentials->real_user = credentials->saved_user = KeepId;
    credentials->group = credentials->real_group = credentials->saved_group = KeepId;
    credentials->rights = 0;
    return false;
}

int SetPosix(uint64_t (*call)(uint64_t, uint64_t, uint64_t), uint32_t id)
{
    uint64_t real = 0;
    if (!FeatherOS::LibC::PosixSetArguments(id, &real))
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(call(real, 0, 0));
}

int SetEffective(uint64_t (*call)(uint64_t, uint64_t, uint64_t), uint32_t id)
{
    if (id == KeepId)
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(call(KeepId, id, KeepId));
}

} // namespace

uid_t getuid(void)
{
    ProcessCredentials own;
    ReadOwn(&own);
    return own.real_user;
}

uid_t geteuid(void)
{
    ProcessCredentials own;
    ReadOwn(&own);
    return own.user;
}

gid_t getgid(void)
{
    ProcessCredentials own;
    ReadOwn(&own);
    return own.real_group;
}

gid_t getegid(void)
{
    ProcessCredentials own;
    ReadOwn(&own);
    return own.group;
}

int getgroups(int size, gid_t* list)
{
    ProcessCredentials own;
    ReadOwn(&own);
    if (size != 0 && list == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    const int count = FeatherOS::LibC::CopyGroups(own, size, list);
    if (count < 0)
    {
        errno = EINVAL;
    }
    return count;
}

char* getlogin(void)
{
    static char name[] = "root";
    ProcessCredentials own;
    ReadOwn(&own);
    if (own.real_user != 0)
    {
        errno = ENXIO;
        return nullptr;
    }
    return name;
}

int setuid(uid_t uid)
{
    return SetPosix(FeatherOS::User::SetUserIds, uid);
}

int setgid(gid_t gid)
{
    return SetPosix(FeatherOS::User::SetGroupIds, gid);
}

int seteuid(uid_t uid)
{
    return SetEffective(FeatherOS::User::SetUserIds, uid);
}

int setegid(gid_t gid)
{
    return SetEffective(FeatherOS::User::SetGroupIds, gid);
}

int getresuid(uid_t* real, uid_t* effective, uid_t* saved)
{
    if (real == nullptr || effective == nullptr || saved == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    ProcessCredentials own;
    ReadOwn(&own);
    *real = own.real_user;
    *effective = own.user;
    *saved = own.saved_user;
    return 0;
}

int getresgid(gid_t* real, gid_t* effective, gid_t* saved)
{
    if (real == nullptr || effective == nullptr || saved == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    ProcessCredentials own;
    ReadOwn(&own);
    *real = own.real_group;
    *effective = own.group;
    *saved = own.saved_group;
    return 0;
}

int setresuid(uid_t real, uid_t effective, uid_t saved)
{
    return Check<int>(FeatherOS::User::SetUserIds(real, effective, saved));
}

int setresgid(gid_t real, gid_t effective, gid_t saved)
{
    return Check<int>(FeatherOS::User::SetGroupIds(real, effective, saved));
}

int issetugid(void)
{
    return FeatherOS::LibC::ProgramIsSetId(
               static_cast<const FeatherOS::User::ProgramArguments*>(featheros_arguments_page()))
               ? 1
               : 0;
}

int feather_credentials(struct feather_credentials* credentials)
{
    if (credentials == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    static_assert(sizeof(struct feather_credentials) == sizeof(ProcessCredentials));
    return Check<int>(
        FeatherOS::User::ReadCredentials(reinterpret_cast<ProcessCredentials*>(credentials)));
}

int feather_restrict(uint64_t rights)
{
    return Check<int>(FeatherOS::User::Restrict(rights));
}

int feather_peer(int descriptor, struct feather_peer_credentials* credentials)
{
    if (credentials == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    static_assert(sizeof(struct feather_peer_credentials) ==
                  sizeof(FeatherOS::User::PeerCredentials));
    return Check<int>(FeatherOS::User::GetSocketOption(static_cast<uint64_t>(descriptor),
                                                       FeatherOS::User::SocketOptionPeerCredentials,
                                                       credentials));
}
