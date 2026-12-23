#ifndef FEATHEROS_LIBC_SYS_TIME_H
#define FEATHEROS_LIBC_SYS_TIME_H

#include <sys/cdefs.h>
#include <sys/types.h>

struct timeval
{
    time_t tv_sec;
    suseconds_t tv_usec;
};

#define ITIMER_REAL 0
#define ITIMER_VIRTUAL 1
#define ITIMER_PROF 2

struct itimerval
{
    struct timeval it_interval;
    struct timeval it_value;
};

__BEGIN_DECLS
// CLOCK_REALTIME in microseconds; zone must be null (EINVAL otherwise).
int gettimeofday(struct timeval* time, void* zone);
// No timer delivers a signal, as with alarm: setitimer arms nothing, reports a disarmed old timer
// and returns 0; getitimer reports a disarmed timer. Other timers than ITIMER_REAL, ITIMER_VIRTUAL
// and ITIMER_PROF fail with EINVAL.
int setitimer(int which, const struct itimerval* value, struct itimerval* old_value);
int getitimer(int which, struct itimerval* value);
// utimensat with microseconds (times is two timevals or null); lutimes does not follow a link.
int utimes(const char* path, const struct timeval times[2]);
int lutimes(const char* path, const struct timeval times[2]);
__END_DECLS

#endif
