#include "command_line.h"
#include "file_mode.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

constexpr char Usage[] = "usage: chmod <mode> <file>...";
constexpr char Help[] =
    "usage: chmod <mode> <file>...\n"
    "Changes the permission bits of each file; only its owner or uid 0 may. The mode is\n"
    "octal (640, 4755) or symbolic, as POSIX: [ugoa]*[-+=][rwxXst]* clauses joined by\n"
    "commas (u+x,g-w; go=u), where no who letters leave out the bits of the umask.";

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
    const mode_t file_mask = umask(0);
    umask(file_mask);
    int status = 0;
    for (int index = 2; index < argc; ++index)
    {
        struct stat before;
        if (stat(argv[index], &before) != 0)
        {
            printf("chmod: %s: %s\n", argv[index], strerror(errno));
            status = 1;
            continue;
        }
        mode_t mode = 0;
        if (!FeatherOS::User::ParseMode(argv[1], before.st_mode, file_mask, S_ISDIR(before.st_mode),
                                        &mode))
        {
            printf("chmod: invalid mode: %s\n", argv[1]);
            return 1;
        }
        if (chmod(argv[index], mode) != 0)
        {
            printf("chmod: %s: %s\n", argv[index], strerror(errno));
            status = 1;
        }
    }
    return status;
}
