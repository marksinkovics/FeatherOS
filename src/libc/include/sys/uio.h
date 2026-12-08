#ifndef FEATHEROS_LIBC_SYS_UIO_H
#define FEATHEROS_LIBC_SYS_UIO_H

#include <stddef.h>
#include <sys/types.h>

// For sendmsg and recvmsg only: there is no readv or writev.
struct iovec
{
    void* iov_base;
    size_t iov_len;
};

#endif
