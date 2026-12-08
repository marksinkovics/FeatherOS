#include "account_names.h"
#include "command_line.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

constexpr char Usage[] = "usage: id [-u|-g]";
constexpr char Help[] = "usage: id [-u|-g]\n"
                        "Prints the real and effective user and group ids and the groups, as\n"
                        "uid=0(root) gid=0(root) groups=0(root), with the names from /etc/passwd\n"
                        "and /etc/group where they exist (and the numbers alone where not). -u\n"
                        "prints the effective user id alone, -g the effective group id.";

namespace
{

void PrintUser(const char* prefix, uid_t id)
{
    printf("%s%u", prefix, id);
    char name[64];
    if (FeatherOS::User::UserName(id, name, sizeof(name)))
    {
        printf("(%s)", name);
    }
}

void PrintGroup(const char* prefix, gid_t id)
{
    printf("%s%u", prefix, id);
    char name[64];
    if (FeatherOS::User::GroupName(id, name, sizeof(name)))
    {
        printf("(%s)", name);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "-u") != 0 && strcmp(argv[1], "-g") != 0))
    {
        puts(Usage);
        return 1;
    }
    if (argc == 2)
    {
        printf("%u\n", argv[1][1] == 'u' ? geteuid() : getegid());
        return 0;
    }
    PrintUser("uid=", getuid());
    PrintGroup(" gid=", getgid());
    if (geteuid() != getuid())
    {
        PrintUser(" euid=", geteuid());
    }
    if (getegid() != getgid())
    {
        PrintGroup(" egid=", getegid());
    }
    PrintGroup(" groups=", getegid());
    gid_t groups[16];
    const int count = getgroups(16, groups);
    for (int index = 0; index < count; ++index)
    {
        if (groups[index] != getegid())
        {
            PrintGroup(",", groups[index]);
        }
    }
    putchar('\n');
    return 0;
}
