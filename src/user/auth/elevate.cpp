#include "user/auth/elevate.h"

#include "user/auth/shadow.h"

#include <errno.h>
#include <string.h>

namespace FeatherOS::User::Auth
{

namespace
{

bool IsAdministrator(const AccountFile& group, const PasswdEntry& account)
{
    if (account.gid == AdminGroup)
    {
        return true;
    }
    GroupEntry entry;
    return FindGroupById(group.text, group.length, AdminGroup, &entry) &&
           HasMember(entry, account.name);
}

bool Add(Environment* environment, size_t* count, const char* name, const char* value)
{
    char* line = environment->lines[*count];
    size_t used = 0;
    const char* parts[] = {name, "=", value};
    for (const char* part : parts)
    {
        const size_t length = strlen(part);
        if (length >= EnvironmentLineSize - used)
        {
            return false;
        }
        memcpy(line + used, part, length);
        used += length;
    }
    line[used] = '\0';
    environment->variables[(*count)++] = line;
    environment->variables[*count] = nullptr;
    return true;
}

} // namespace

uint64_t ShellRights(uint64_t own, uint64_t base)
{
    return SessionRights & base & own;
}

uint64_t CommandRights(uint32_t target_uid, uint64_t own, uint64_t base)
{
    return target_uid == RootUser ? own : ShellRights(own, base);
}

bool ParseSudoArguments(int argc, const char* const* argv, SudoArguments* arguments)
{
    *arguments = {false, nullptr, 0};
    int index = 1;
    for (; index < argc && argv[index][0] == '-'; ++index)
    {
        if (strcmp(argv[index], "--") == 0)
        {
            ++index;
            break;
        }
        if (strcmp(argv[index], "-S") == 0 && !arguments->from_input)
        {
            arguments->from_input = true;
        }
        else if (strcmp(argv[index], "-u") == 0 && arguments->user == nullptr && index + 1 < argc)
        {
            arguments->user = argv[++index];
        }
        else
        {
            return false;
        }
    }
    if (index >= argc || argv[index][0] == '\0')
    {
        return false;
    }
    arguments->command = index;
    return true;
}

Permit MaySudo(const AccountFile& passwd, const AccountFile& shadow, const AccountFile& group,
               uint32_t real_uid, PasswdEntry* caller)
{
    const bool found = passwd.whole && FindPasswdById(passwd.text, passwd.length, real_uid, caller);
    if (real_uid == RootUser)
    {
        if (!found)
        {
            *caller = {};
            strcpy(caller->name, "root");
        }
        return Permit::Free;
    }
    if (!passwd.whole || !shadow.whole || !group.whole)
    {
        return Permit::Unreadable;
    }
    if (!found)
    {
        return Permit::NoUser;
    }
    if (!IsAdministrator(group, *caller))
    {
        return Permit::NotAdministrator;
    }
    ShadowEntry entry;
    if (!FindShadowByName(shadow.text, shadow.length, caller->name, &entry) ||
        strcmp(entry.hash, "*") == 0)
    {
        return Permit::NoLogin;
    }
    return entry.hash[0] == '\0' ? Permit::Free : Permit::Password;
}

bool FixedEnvironment(const PasswdEntry& target, const char* sudo_user, Environment* environment)
{
    size_t count = 0;
    environment->variables[0] = nullptr;
    return Add(environment, &count, "PATH", CommandPath) &&
           Add(environment, &count, "HOME", target.home) &&
           Add(environment, &count, "USER", target.name) &&
           Add(environment, &count, "LOGNAME", target.name) &&
           Add(environment, &count, "SHELL",
               target.shell[0] != '\0' ? target.shell : DefaultShell) &&
           (sudo_user == nullptr || Add(environment, &count, "SUDO_USER", sudo_user));
}

Login LoginOf(const AccountFile& shadow, const char* name)
{
    if (!shadow.whole)
    {
        return Login::Unreadable;
    }
    ShadowEntry entry;
    const bool password = FindShadowByName(shadow.text, shadow.length, name, &entry) &&
                          entry.hash[0] != '\0' && strcmp(entry.hash, "*") != 0;
    return password ? Login::Password : Login::None;
}

bool RetryInRoot(int error, const char* home)
{
    return strcmp(home, "/") != 0 && (error == ENOENT || error == EACCES || error == ENOTDIR);
}

} // namespace FeatherOS::User::Auth
