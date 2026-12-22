#include "libc/vector_io.h"

#include <errno.h>
#include <stdint.h>

namespace FeatherOS::LibC
{

ssize_t TransferVector(const struct iovec* vector, int count, TransferFunction transfer,
                       void* context)
{
    if (vector == nullptr || count <= 0 || count > VectorLimit)
    {
        errno = EINVAL;
        return -1;
    }
    size_t total = 0;
    for (int index = 0; index < count; ++index)
    {
        const size_t length = vector[index].iov_len;
        if (length > static_cast<size_t>(INTPTR_MAX) - total)
        {
            errno = EINVAL;
            return -1;
        }
        total += length;
    }
    size_t done = 0;
    for (int index = 0; index < count; ++index)
    {
        const size_t length = vector[index].iov_len;
        if (length == 0)
        {
            continue;
        }
        const ssize_t moved = transfer(context, vector[index].iov_base, length);
        if (moved < 0)
        {
            return done > 0 ? static_cast<ssize_t>(done) : -1;
        }
        done += static_cast<size_t>(moved);
        if (static_cast<size_t>(moved) < length)
        {
            break;
        }
    }
    return static_cast<ssize_t>(done);
}

} // namespace FeatherOS::LibC
