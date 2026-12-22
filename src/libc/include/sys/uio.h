#ifndef FEATHEROS_LIBC_SYS_UIO_H
#define FEATHEROS_LIBC_SYS_UIO_H

#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

struct iovec
{
    void* iov_base;
    size_t iov_len;
};

#define IOV_MAX 1024

ssize_t readv(int descriptor, const struct iovec* vector, int count);
ssize_t writev(int descriptor, const struct iovec* vector, int count);
// The positioned calls seek, transfer and seek back: not atomic against other users of the same
// open file, and ESPIPE on a pipe or terminal.
ssize_t preadv(int descriptor, const struct iovec* vector, int count, off_t offset);
ssize_t pwritev(int descriptor, const struct iovec* vector, int count, off_t offset);

__END_DECLS

#endif
