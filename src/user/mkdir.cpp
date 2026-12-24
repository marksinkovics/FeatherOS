#include "command_line.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

constexpr char Help[] = "usage: mkdir [-p] <directory>...\n"
                        "Creates directories on the disk; -p creates missing parents and accepts "
                        "existing directories.";

namespace
{

bool MakeWithParents(char* path)
{
    for (char* cursor = path + 1; *cursor != '\0'; ++cursor)
    {
        if (*cursor != '/')
        {
            continue;
        }
        *cursor = '\0';
        const int result = mkdir(path, 0777);
        const int error = errno;
        *cursor = '/';
        if (result != 0 && error != EEXIST)
        {
            errno = error;
            return false;
        }
    }
    if (mkdir(path, 0777) == 0)
    {
        return true;
    }
    struct stat information;
    return errno == EEXIST && stat(path, &information) == 0 && S_ISDIR(information.st_mode);
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    bool parents = false;
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; ++first)
    {
        if (strcmp(argv[first], "-p") == 0)
        {
            parents = true;
        }
        else if (strncmp(argv[first], "-m", 2) == 0 && argv[first][2] == '\0')
        {
            ++first;
        }
        else if (strcmp(argv[first], "--") == 0)
        {
            ++first;
            break;
        }
    }
    if (argc <= first)
    {
        puts("usage: mkdir [-p] <directory>...");
        return 1;
    }
    int status = 0;
    for (int index = first; index < argc; ++index)
    {
        const bool made = parents ? MakeWithParents(argv[index]) : mkdir(argv[index], 0777) == 0;
        if (!made)
        {
            printf("mkdir: %s: cannot create the directory: %s\n", argv[index], strerror(errno));
            status = 1;
        }
    }
    return status;
}
