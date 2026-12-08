#ifndef FEATHEROS_USER_AUTH_SHADOW_FILE_H
#define FEATHEROS_USER_AUTH_SHADOW_FILE_H

#include <stddef.h>
#include <sys/types.h>

namespace FeatherOS::User::Auth
{

enum class Commit
{
    Done,
    // An open reader of path kept the rename from happening for the whole time asked.
    Busy,
    Failed,
};

// Replaces path with data by writing temporary (truncated if a killed run left it), closing it,
// giving it mode (a volume that stores none refuses with EPERM), syncing and renaming it over path,
// so path holds the old file or the new one and never a part (docs/design/security.md 5.9). The
// filesystem refuses a rename over an open file with EBUSY, tried again for busy_milliseconds.
// temporary is removed unless Done.
Commit CommitFile(const char* path, const char* temporary, const char* data, size_t length,
                  unsigned busy_milliseconds, mode_t mode = 0600);

} // namespace FeatherOS::User::Auth

#endif
