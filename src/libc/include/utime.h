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
// The kernel has no call that sets file times: utime fails with ENOSYS (a kernel change would
// need a SetFileTimes call taking a path and two times, and the file systems to store them).
int utime(const char* path, const struct utimbuf* times);
__END_DECLS

#endif
