#include "user/account_names.h"

#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>

namespace FeatherOS::User
{
namespace
{

struct Remembered
{
    bool filled;
    bool found;
    unsigned id;
    char name[64];
};

Remembered last_user;
Remembered last_group;

void Fill(Remembered* memory, unsigned id, const char* name)
{
    memory->filled = true;
    memory->id = id;
    memory->found = name != nullptr && strlen(name) < sizeof(memory->name);
    if (memory->found)
    {
        strcpy(memory->name, name);
    }
}

bool Copy(const Remembered& memory, char* out, size_t capacity)
{
    if (!memory.found || strlen(memory.name) >= capacity)
    {
        return false;
    }
    strcpy(out, memory.name);
    return true;
}

} // namespace

bool UserName(uid_t uid, char* out, size_t capacity)
{
    if (!last_user.filled || last_user.id != uid)
    {
        const passwd* entry = getpwuid(uid);
        Fill(&last_user, uid, entry != nullptr ? entry->pw_name : nullptr);
    }
    return Copy(last_user, out, capacity);
}

bool GroupName(gid_t gid, char* out, size_t capacity)
{
    if (!last_group.filled || last_group.id != gid)
    {
        const group* entry = getgrgid(gid);
        Fill(&last_group, gid, entry != nullptr ? entry->gr_name : nullptr);
    }
    return Copy(last_group, out, capacity);
}

void UserLabel(uid_t uid, char* out, size_t capacity)
{
    if (!UserName(uid, out, capacity))
    {
        snprintf(out, capacity, "%u", uid);
    }
}

void GroupLabel(gid_t gid, char* out, size_t capacity)
{
    if (!GroupName(gid, out, capacity))
    {
        snprintf(out, capacity, "%u", gid);
    }
}

} // namespace FeatherOS::User
