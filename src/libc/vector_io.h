#ifndef FEATHEROS_LIBC_VECTOR_IO_H
#define FEATHEROS_LIBC_VECTOR_IO_H

#include <stddef.h>
#include <sys/types.h>
#include <sys/uio.h>

namespace FeatherOS::LibC
{

constexpr int VectorLimit = 1024;

using TransferFunction = ssize_t (*)(void* context, void* buffer, size_t count);

// readv and writev on top of a single-buffer transfer. EINVAL for a count outside 1..VectorLimit or
// a total above SSIZE_MAX; stops at the first short transfer; an error after some bytes moved
// returns the bytes so far.
ssize_t TransferVector(const struct iovec* vector, int count, TransferFunction transfer,
                       void* context);

} // namespace FeatherOS::LibC

#endif
