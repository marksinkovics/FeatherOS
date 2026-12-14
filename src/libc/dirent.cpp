#include "libc/directory_stream.h"
#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static_assert(DT_DIR == FeatherOS::User::ModeDirectory >> FeatherOS::User::EntryTypeShift &&
              DT_REG == FeatherOS::User::ModeRegular >> FeatherOS::User::EntryTypeShift &&
              DT_LNK == FeatherOS::User::ModeSymbolicLink >> FeatherOS::User::EntryTypeShift &&
              DT_CHR == FeatherOS::User::ModeCharacterDevice >> FeatherOS::User::EntryTypeShift &&
              DT_BLK == FeatherOS::User::ModeBlockDevice >> FeatherOS::User::EntryTypeShift &&
              DT_FIFO == FeatherOS::User::ModeFifo >> FeatherOS::User::EntryTypeShift &&
              DT_SOCK == FeatherOS::User::ModeSocket >> FeatherOS::User::EntryTypeShift);

// The path is resolved to its physical form when the directory is opened, so a later chdir, or a
// symbolic link changed on the way, does not change which directory the stream reads.
struct FeatherDirectory
{
    char path[PATH_MAX];
    FeatherOS::LibC::DirectoryStream stream;
    struct dirent entry;
};

DIR* opendir(const char* path)
{
    struct stat status;
    if (stat(path, &status) != 0)
    {
        return nullptr;
    }
    if (!S_ISDIR(status.st_mode))
    {
        errno = ENOTDIR;
        return nullptr;
    }
    auto* directory = static_cast<DIR*>(calloc(1, sizeof(DIR)));
    if (directory == nullptr)
    {
        return nullptr;
    }
    if (realpath(path, directory->path) == nullptr)
    {
        free(directory);
        return nullptr;
    }
    const uint64_t opened = FeatherOS::LibC::OpenDirectoryStream(
        directory->stream, directory->path, FeatherOS::User::ReadDirectoryEntries);
    if (FeatherOS::LibC::Check<int>(opened) != 0)
    {
        free(directory);
        return nullptr;
    }
    return directory;
}

struct dirent* readdir(DIR* directory)
{
    const FeatherOS::User::DirectoryEntry* entry = nullptr;
    const uint64_t result = FeatherOS::LibC::NextDirectoryEntry(
        directory->stream, directory->path, FeatherOS::User::ReadDirectoryEntries, &entry);
    static_assert(sizeof(directory->entry.d_name) == sizeof(entry->name) &&
                  PATH_MAX == FeatherOS::User::MaximumPathLength &&
                  NAME_MAX == FeatherOS::User::MaximumNameLength);
    // The end of the listing leaves errno alone, which tells it from a failure.
    if (FeatherOS::LibC::Check<int>(result) != 0 || entry == nullptr)
    {
        return nullptr;
    }
    directory->entry.d_ino = static_cast<ino_t>(entry->node);
    directory->entry.d_type = static_cast<unsigned char>(entry->type);
    memcpy(directory->entry.d_name, entry->name, sizeof(directory->entry.d_name));
    directory->entry.d_name[sizeof(directory->entry.d_name) - 1] = '\0';
    return &directory->entry;
}

void rewinddir(DIR* directory)
{
    directory->stream = {};
}

int closedir(DIR* directory)
{
    free(directory);
    return 0;
}
