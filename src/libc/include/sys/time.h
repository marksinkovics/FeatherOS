#ifndef FEATHEROS_LIBC_SYS_TIME_H
#define FEATHEROS_LIBC_SYS_TIME_H

#include <sys/cdefs.h>
#include <sys/types.h>

struct timeval
{
    time_t tv_sec;
    suseconds_t tv_usec;
};

__BEGIN_DECLS
// CLOCK_REALTIME in microseconds; zone must be null (EINVAL otherwise).
int gettimeofday(struct timeval* time, void* zone);
__END_DECLS

#endif
