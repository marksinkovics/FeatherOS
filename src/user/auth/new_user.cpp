#include "user/auth/new_user.h"

#include "user/auth/account_files.h"
#include "user/auth/shadow.h"

#include <stdio.h>
#include <string.h>

namespace FeatherOS::User::Auth
{

namespace
{

// What a walk over a file found about a name and a number.
struct Scan
{
    bool sound;
    bool full;
    // The lines with the name; bare and gid are of the last one.
    unsigned names;
    // The line holds only what useradd writes: no members, or no login.
    bool bare;
    uint32_t gid;
    // A user or group of another name has the number.
    bool id_taken;
};

template <typename Entry, typename Walk, typename Visit>
void ForEach(const AccountFile& file, Walk walk, Scan* scan, Visit visit)
{
    if (!file.whole)
    {
        return;
    }
    const char* cursor = file.text;
    const char* const end = file.text + file.length;
    size_t lines = 0;
    Entry entry;
    for (;;)
    {
        switch (walk(&cursor, end, &lines, &entry))
        {
        case Next::Entry:
            visit(entry);
            break;
        case Next::End:
            scan->sound = true;
            scan->full = lines >= MaximumLines;
            return;
        case Next::Malformed:
        case Next::TooMany:
            return;
        }
    }
}

Scan ScanPasswd(const AccountFile& file, const char* name, uint32_t id)
{
    Scan scan{};
    ForEach<PasswdEntry>(file, NextPasswd, &scan,
                         [&](const PasswdEntry& entry)
                         {
                             if (strcmp(entry.name, name) == 0)
                             {
                                 ++scan.names;
                             }
                             else
                             {
                                 scan.id_taken |= entry.uid == id || entry.gid == id;
                             }
                         });
    return scan;
}

Scan ScanGroup(const AccountFile& file, const char* name, uint32_t id)
{
    Scan scan{};
    ForEach<GroupEntry>(file, NextGroup, &scan,
                        [&](const GroupEntry& entry)
                        {
                            if (strcmp(entry.name, name) == 0)
                            {
                                ++scan.names;
                                scan.bare = entry.members[0] == '\0';
                                scan.gid = entry.gid;
                            }
                            else
                            {
                                scan.id_taken |= entry.gid == id;
                            }
                        });
    return scan;
}

Scan ScanShadow(const AccountFile& file, const char* name)
{
    Scan scan{};
    ForEach<ShadowEntry>(file, NextShadow, &scan,
                         [&](const ShadowEntry& entry)
                         {
                             if (strcmp(entry.name, name) == 0)
                             {
                                 ++scan.names;
                                 scan.bare = strcmp(entry.hash, "*") == 0;
                             }
                         });
    return scan;
}

bool Append(const AccountFile& file, const char* line, char* out, size_t* out_length)
{
    const size_t length = strlen(line);
    const bool newline = file.length != 0 && file.text[file.length - 1] != '\n';
    if (file.length + (newline ? 1 : 0) + length > AccountFileCapacity)
    {
        return false;
    }
    memcpy(out, file.text, file.length);
    size_t used = file.length;
    if (newline)
    {
        out[used++] = '\n';
    }
    // Not a string: out has no room for a NUL when the line ends at the capacity.
    for (size_t index = 0; index < length; ++index)
    {
        out[used++] = line[index];
    }
    *out_length = used;
    return true;
}

} // namespace

AddUser PlanNewUser(const AccountFile& passwd, const AccountFile& group, const AccountFile& shadow,
                    const NewUser& user, NewFiles* files)
{
    const size_t name_length = strlen(user.name);
    if (!ValidName(user.name, name_length))
    {
        return AddUser::BadName;
    }
    const size_t full_length = strlen(user.full_name);
    if (full_length > MaximumFullNameLength || strpbrk(user.full_name, ":\n") != nullptr)
    {
        return AddUser::BadFullName;
    }
    const Scan in_passwd = ScanPasswd(passwd, user.name, 0);
    const Scan in_group = ScanGroup(group, user.name, 0);
    const Scan in_shadow = ScanShadow(shadow, user.name);
    if (!in_passwd.sound || !in_group.sound || !in_shadow.sound)
    {
        return AddUser::BadFiles;
    }
    // A run that stopped before passwd left its group, and maybe its shadow line: finished here.
    // A shadow line with anything else would hand its password to the new user.
    const bool resumed = in_passwd.names == 0 && in_group.names == 1 && in_group.bare &&
                         (in_shadow.names == 0 || (in_shadow.names == 1 && in_shadow.bare));
    if (!resumed && (in_passwd.names != 0 || in_group.names != 0 || in_shadow.names != 0))
    {
        return AddUser::NameTaken;
    }
    if (resumed && user.has_uid && user.uid != in_group.gid)
    {
        return AddUser::NameTaken;
    }
    if (in_passwd.full || (!resumed && in_group.full) || (in_shadow.names == 0 && in_shadow.full))
    {
        return AddUser::BadFiles;
    }
    const auto is_taken = [&](uint32_t id)
    {
        return id == RootUser || id > MaximumId || ScanPasswd(passwd, user.name, id).id_taken ||
               ScanGroup(group, user.name, id).id_taken;
    };
    uint32_t uid = FirstPersonId;
    if (resumed)
    {
        uid = in_group.gid;
    }
    else if (user.has_uid)
    {
        uid = user.uid;
    }
    bool taken = is_taken(uid);
    if (resumed && taken)
    {
        return AddUser::NameTaken;
    }
    if (user.has_uid && taken)
    {
        return AddUser::IdTaken;
    }
    while (taken)
    {
        if (uid == MaximumId)
        {
            return AddUser::NoId;
        }
        taken = is_taken(++uid);
    }

    char line[MaximumLineLength + 2];
    const auto number = static_cast<unsigned>(uid);
    int written = snprintf(line, sizeof(line), "%s:x:%u:%u:%s:/home/%s:/system/shell\n", user.name,
                           number, number, user.full_name, user.name);
    if (written < 0 || static_cast<size_t>(written) > MaximumLineLength + 1 ||
        !Append(passwd, line, files->passwd, &files->passwd_length))
    {
        return AddUser::BadFiles;
    }
    snprintf(line, sizeof(line), "%s:x:%u:\n", user.name, number);
    if (!Append(group, resumed ? "" : line, files->group, &files->group_length))
    {
        return AddUser::BadFiles;
    }
    snprintf(line, sizeof(line), "%s:*\n", user.name);
    if (!Append(shadow, in_shadow.names != 0 ? "" : line, files->shadow, &files->shadow_length))
    {
        return AddUser::BadFiles;
    }
    files->uid = uid;
    return AddUser::Done;
}

} // namespace FeatherOS::User::Auth
