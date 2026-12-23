#ifndef FEATHEROS_LIBC_UTIME_H
#define FEATHEROS_LIBC_UTIME_H

#include <sys/cdefs.h>
#include <sys/types.h>

struct utimbuf
{
    time_t actime;
    time_t modtime;
};

__BEGIN_DECLS
// utimensat on the whole seconds of times, or now for a null times.
int utime(const char* path, const struct utimbuf* times);
__END_DECLS

#endif
