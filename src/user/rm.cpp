#include "command_line.h"
#include "tools/tool_io.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

constexpr char Help[] =
    "usage: rm [-f] [-r] <file>...\n"
    "Deletes files on the disk; -f ignores files that do not exist, -r (or -R)\n"
    "also deletes directories with everything in them.";

namespace
{

struct Removal
{
    bool force;
    int status = 0;
};

void Report(const char* path, int error, Removal* removal)
{
    if (removal->force && error == ENOENT)
    {
        return;
    }
    printf("rm: %s%s\n", path,
           error == ENOENT  ? ": no such file"
           : error == EBUSY ? ": the file is open"
           : error == EROFS ? ": read-only file system"
                            : ": cannot remove");
    removal->status = 1;
}

bool Remove(const WalkEntry& entry, void* data)
{
    auto* removal = static_cast<Removal*>(data);
    if ((entry.directory ? rmdir(entry.path.c_str()) : unlink(entry.path.c_str())) != 0)
    {
        Report(entry.path.c_str(), errno, removal);
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    Removal removal{false};
    bool recursive = false;
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; ++first)
    {
        if (strcmp(argv[first], "--") == 0)
        {
            ++first;
            break;
        }
        for (const char* c = argv[first] + 1; *c != '\0'; ++c)
        {
            removal.force = removal.force || *c == 'f';
            recursive = recursive || *c == 'r' || *c == 'R';
        }
    }
    if (argc <= first)
    {
        if (removal.force)
        {
            return 0;
        }
        puts("usage: rm [-f] [-r] <file>...");
        return 1;
    }
    for (int index = first; index < argc; ++index)
    {
        struct stat information;
        if (recursive && lstat(argv[index], &information) == 0 && S_ISDIR(information.st_mode))
        {
            Walk(argv[index], true, Remove, &removal);
        }
        else if (unlink(argv[index]) != 0)
        {
            Report(argv[index], errno, &removal);
        }
    }
    return removal.status;
}
