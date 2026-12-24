#include "command_line.h"
#include "file_mode.h"
#include "tools/tool_io.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

constexpr char Usage[] = "usage: chmod [-R] <mode> <file>...";
constexpr char Help[] =
    "usage: chmod [-R] <mode> <file>...\n"
    "Changes the permission bits of each file; only its owner or uid 0 may. The mode is\n"
    "octal (640, 4755) or symbolic, as POSIX: [ugoa]*[-+=][rwxXst]* clauses joined by\n"
    "commas (u+x,g-w; go=u), where no who letters leave out the bits of the umask.";

namespace
{

struct Change
{
    const char* spec;
    mode_t mask;
    int status;
};

bool ChangeOne(const char* path, Change* change)
{
    struct stat before;
    if (stat(path, &before) != 0)
    {
        printf("chmod: %s: %s\n", path, strerror(errno));
        change->status = 1;
        return true;
    }
    mode_t mode = 0;
    if (!FeatherOS::User::ParseMode(change->spec, before.st_mode, change->mask,
                                    S_ISDIR(before.st_mode), &mode))
    {
        printf("chmod: invalid mode: %s\n", change->spec);
        change->status = 1;
        return false;
    }
    if (chmod(path, mode) != 0)
    {
        printf("chmod: %s: %s\n", path, strerror(errno));
        change->status = 1;
    }
    return true;
}

bool ChangeEntry(const FeatherOS::User::Tools::WalkEntry& entry, void* context)
{
    if (entry.link)
    {
        return true;
    }
    return ChangeOne(entry.path.c_str(), static_cast<Change*>(context));
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const bool recursive = argc > 1 && (strcmp(argv[1], "-R") == 0 || strcmp(argv[1], "-r") == 0);
    const int mode_index = recursive ? 2 : 1;
    if (argc < mode_index + 2)
    {
        puts(Usage);
        return 1;
    }
    Change change{argv[mode_index], umask(0), 0};
    umask(change.mask);
    for (int index = mode_index + 1; index < argc; ++index)
    {
        if (recursive)
        {
            FeatherOS::User::Tools::Walk(argv[index], false, ChangeEntry, &change);
        }
        else
        {
            ChangeOne(argv[index], &change);
        }
    }
    return change.status;
}
