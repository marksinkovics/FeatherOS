#include "command_line.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

constexpr char Help[] = "usage: rm [-f] <file>...\n"
                        "Deletes files on the disk; -f ignores files that do not exist.";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    int first = 1;
    bool force = false;
    if (argc > 1 && strcmp(argv[1], "-f") == 0)
    {
        force = true;
        first = 2;
    }
    if (argc <= first)
    {
        if (force)
        {
            return 0;
        }
        puts("usage: rm [-f] <file>...");
        return 1;
    }
    int status = 0;
    for (int index = first; index < argc; ++index)
    {
        if (unlink(argv[index]) == 0 || (force && errno == ENOENT))
        {
            continue;
        }
        printf("rm: %s%s\n", argv[index],
               errno == ENOENT  ? ": no such file"
               : errno == EBUSY ? ": the file is open"
               : errno == EROFS ? ": read-only file system"
                                : ": cannot remove");
        status = 1;
    }
    return status;
}
