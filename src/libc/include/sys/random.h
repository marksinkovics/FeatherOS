#ifndef FEATHEROS_LIBC_SYS_RANDOM_H
#define FEATHEROS_LIBC_SYS_RANDOM_H

#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM 0x0002

// Up to 4096 bytes per call from the kernel's generator, which never blocks; the return is the
// count written (it may be short for a larger request), or -1 with EINVAL for unknown flags and
// EFAULT for a bad buffer.
ssize_t getrandom(void* buffer, size_t length, unsigned int flags);
// At most 256 bytes; 0 on success, -1 with EIO for a larger request.
int getentropy(void* buffer, size_t length);

__END_DECLS

#endif
