#include "user/auth/accounts.h"

#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <string.h>
#include <unistd.h>

namespace
{

using FeatherOS::User::Auth::GroupEntry;
using FeatherOS::User::Auth::PasswdEntry;

constexpr size_t TextCapacity =
    FeatherOS::User::Auth::MaximumLines * (FeatherOS::User::Auth::MaximumLineLength + 1);

// Reads what the lookups consider: the first MaximumLines lines fit in TextCapacity bytes. The
// file is open only for the read, because an open file blocks a rename over it (passwd).
size_t ReadAccounts(const char* path, char* text)
{
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return 0;
    }
    size_t filled = 0;
    while (filled < TextCapacity)
    {
        const ssize_t count = read(descriptor, text + filled, TextCapacity - filled);
        if (count <= 0)
        {
            break;
        }
        filled += static_cast<size_t>(count);
    }
    close(descriptor);
    return filled;
}

PasswdEntry passwd_entry;
passwd passwd_result;
char password_placeholder[] = "x";

passwd* Publish()
{
    passwd_result.pw_name = passwd_entry.name;
    passwd_result.pw_passwd = password_placeholder;
    passwd_result.pw_uid = passwd_entry.uid;
    passwd_result.pw_gid = passwd_entry.gid;
    passwd_result.pw_gecos = passwd_entry.full_name;
    passwd_result.pw_dir = passwd_entry.home;
    passwd_result.pw_shell = passwd_entry.shell;
    return &passwd_result;
}

GroupEntry group_entry;
group group_result;
char group_members[FeatherOS::User::Auth::MaximumMembersLength + 1];
char* group_member_list[FeatherOS::User::Auth::MaximumMembersLength / 2 + 2];

group* Publish(const GroupEntry& entry)
{
    group_entry = entry;
    const int count = FeatherOS::User::Auth::SplitMembers(
        group_entry, group_members, sizeof(group_members), group_member_list,
        sizeof(group_member_list) / sizeof(char*) - 1);
    if (count < 0)
    {
        return nullptr;
    }
    group_member_list[count] = nullptr;
    group_result.gr_name = group_entry.name;
    group_result.gr_passwd = password_placeholder;
    group_result.gr_gid = group_entry.gid;
    group_result.gr_mem = group_member_list;
    return &group_result;
}

} // namespace

struct passwd* getpwnam(const char* name)
{
    char text[TextCapacity];
    const size_t length = ReadAccounts(_PATH_PASSWD, text);
    return FeatherOS::User::Auth::FindPasswdByName(text, length, name, &passwd_entry) ? Publish()
                                                                                      : nullptr;
}

struct passwd* getpwuid(uid_t uid)
{
    char text[TextCapacity];
    const size_t length = ReadAccounts(_PATH_PASSWD, text);
    return FeatherOS::User::Auth::FindPasswdById(text, length, uid, &passwd_entry) ? Publish()
                                                                                   : nullptr;
}

struct group* getgrnam(const char* name)
{
    char text[TextCapacity];
    const size_t length = ReadAccounts(_PATH_GROUP, text);
    GroupEntry found;
    return FeatherOS::User::Auth::FindGroupByName(text, length, name, &found) ? Publish(found)
                                                                              : nullptr;
}

struct group* getgrgid(gid_t gid)
{
    char text[TextCapacity];
    const size_t length = ReadAccounts(_PATH_GROUP, text);
    GroupEntry found;
    return FeatherOS::User::Auth::FindGroupById(text, length, gid, &found) ? Publish(found)
                                                                           : nullptr;
}
