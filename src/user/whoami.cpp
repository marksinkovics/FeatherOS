#include "account_names.h"
#include "command_line.h"

#include <stdio.h>
#include <unistd.h>

constexpr char Help[] =
    "usage: whoami\n"
    "Prints the name of the effective user from /etc/passwd, or its number when\n"
    "there is no such account.";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc != 1)
    {
        puts("usage: whoami");
        return 1;
    }
    char name[64];
    FeatherOS::User::UserLabel(geteuid(), name, sizeof(name));
    puts(name);
    return 0;
}
