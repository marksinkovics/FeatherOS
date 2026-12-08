#include "command_line.h"
#include "file_mode.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

constexpr char Usage[] = "usage: chown <uid>[:<gid>] <file>...";
constexpr char Help[] =
    "usage: chown <uid>[:<gid>] <file>...\n"
    "       chown :<gid> <file>...\n"
    "Changes the owner and group of each file, which only uid 0 may do (a file's owner may\n"
    "change its group to one it belongs to). Ids are numbers: there are no account names yet.";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc < 3)
    {
        puts(Usage);
        return 1;
    }
    uid_t user = FeatherOS::User::KeepId;
    gid_t group = FeatherOS::User::KeepId;
    if (!FeatherOS::User::ParseOwner(argv[1], &user, &group))
    {
        printf("chown: invalid owner: %s (numeric ids only)\n", argv[1]);
        return 1;
    }
    int status = 0;
    for (int index = 2; index < argc; ++index)
    {
        if (chown(argv[index], user, group) != 0)
        {
            printf("chown: %s: %s\n", argv[index], strerror(errno));
            status = 1;
        }
    }
    return status;
}
