#include "user/auth/shadow_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

namespace
{

constexpr unsigned RetryMicroseconds = 20000;

bool WriteAll(int descriptor, const char* data, size_t length)
{
    size_t done = 0;
    while (done < length)
    {
        const ssize_t count = write(descriptor, data + done, length - done);
        if (count <= 0)
        {
            return false;
        }
        done += static_cast<size_t>(count);
    }
    return true;
}

} // namespace

Commit CommitFile(const char* path, const char* temporary, const char* data, size_t length,
                  unsigned busy_milliseconds, mode_t mode)
{
    const int descriptor = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (descriptor < 0)
    {
        return Commit::Failed;
    }
    // An open file cannot be renamed, so it is closed before the rename.
    const bool written = WriteAll(descriptor, data, length);
    const bool closed = close(descriptor) == 0;
    // A leftover keeps its old mode through O_TRUNC, so it is set again.
    if (!written || !closed || (chmod(temporary, mode) != 0 && errno != EPERM))
    {
        unlink(temporary);
        return Commit::Failed;
    }
    sync();
    unsigned waited = 0;
    for (;;)
    {
        if (rename(temporary, path) == 0)
        {
            return Commit::Done;
        }
        if (errno != EBUSY || waited >= busy_milliseconds * 1000)
        {
            break;
        }
        usleep(RetryMicroseconds);
        waited += RetryMicroseconds;
    }
    const int error = errno;
    unlink(temporary);
    return error == EBUSY ? Commit::Busy : Commit::Failed;
}

} // namespace FeatherOS::User::Auth
