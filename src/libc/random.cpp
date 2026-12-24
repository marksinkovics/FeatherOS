#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <sys/random.h>

ssize_t getrandom(void* buffer, size_t length, unsigned int flags)
{
    return FeatherOS::LibC::Check<ssize_t>(FeatherOS::User::GetRandom(buffer, length, flags));
}

int getentropy(void* buffer, size_t length)
{
    constexpr size_t MaximumEntropyRequest = 256;
    if (length > MaximumEntropyRequest)
    {
        errno = EIO;
        return -1;
    }
    auto* bytes = static_cast<unsigned char*>(buffer);
    while (length > 0)
    {
        const ssize_t count = getrandom(bytes, length, 0);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            return -1;
        }
        bytes += count;
        length -= static_cast<size_t>(count);
    }
    return 0;
}
