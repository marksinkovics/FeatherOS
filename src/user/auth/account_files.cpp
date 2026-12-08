#include "user/auth/account_files.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

namespace
{

constexpr unsigned RetryMicroseconds = 20000;

} // namespace

int OpenWaiting(const char* path, int flags, unsigned milliseconds)
{
    unsigned waited = 0;
    for (;;)
    {
        const int descriptor = open(path, flags | O_CLOEXEC, 0600);
        if (descriptor >= 0 || errno != EBUSY || waited >= milliseconds * 1000)
        {
            return descriptor;
        }
        usleep(RetryMicroseconds);
        waited += RetryMicroseconds;
    }
}

AccountFile ReadAccountFile(const char* path, char* buffer, unsigned busy_milliseconds)
{
    AccountFile file{buffer, 0, false};
    const int descriptor = OpenWaiting(path, O_RDONLY, busy_milliseconds);
    if (descriptor < 0)
    {
        return file;
    }
    for (;;)
    {
        const ssize_t count =
            read(descriptor, buffer + file.length, AccountFileCapacity - file.length);
        if (count < 0)
        {
            break;
        }
        if (count == 0)
        {
            file.whole = true;
            break;
        }
        file.length += static_cast<size_t>(count);
        if (file.length == AccountFileCapacity)
        {
            break;
        }
    }
    close(descriptor);
    return file;
}

bool MakeAuthDirectory(const char* path)
{
    if (mkdir(path, 0700) != 0 && errno != EEXIST)
    {
        return false;
    }
    struct stat status{};
    return lstat(path, &status) == 0 && S_ISDIR(status.st_mode) && status.st_uid == geteuid() &&
           chmod(path, 0700) == 0;
}

} // namespace FeatherOS::User::Auth
