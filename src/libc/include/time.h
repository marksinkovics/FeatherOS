#ifndef FEATHEROS_LIBC_TIME_H
#define FEATHEROS_LIBC_TIME_H

#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>

// The wall clock advances by timer ticks, 10 ms each; CLOCK_MONOTONIC counts nanoseconds since the
// kernel's timer started, read from a fine counter between ticks (10 ms steps on an x86-64 CPU
// whose TSC is not trusted). localtime, mktime and strftime's %Z and %z follow the process's zone:
// TZ (a file name under /system/zoneinfo/ or a POSIX string), else the name in /etc/timezone, else
// UTC.
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1

typedef int clockid_t;
typedef long clock_t;
#define CLOCKS_PER_SEC 1000000L

struct tm
{
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};

struct timespec
{
    time_t tv_sec;
    long tv_nsec;
};

__BEGIN_DECLS

time_t time(time_t* result);
// No per-process CPU time exists: this is CLOCK_MONOTONIC microseconds since the first call, so it
// counts time asleep too and the first call returns 0.
clock_t clock(void);
// Dates before 1970 are not supported and fail with EOVERFLOW.
struct tm* gmtime(const time_t* seconds);
struct tm* gmtime_r(const time_t* seconds, struct tm* result);
extern char* tzname[2];
extern long timezone;
extern int daylight;
void tzset(void);

struct tm* localtime(const time_t* seconds);
struct tm* localtime_r(const time_t* seconds, struct tm* result);
// Normalizes out-of-range fields, such as day 32, and fills in tm_wday and tm_yday.
time_t mktime(struct tm* time);
time_t timegm(struct tm* time);
size_t strftime(char* buffer, size_t size, const char* format, const struct tm* time);
char* asctime(const struct tm* time);
char* ctime(const time_t* seconds);
int clock_gettime(clockid_t clock, struct timespec* result);
int clock_getres(clockid_t clock, struct timespec* resolution);
// Only CLOCK_REALTIME can be set, and the timer must be running.
int clock_settime(clockid_t clock, const struct timespec* time);
// A signal cuts it short with EINTR and the time left in remaining.
int nanosleep(const struct timespec* duration, struct timespec* remaining);

__END_DECLS

#endif
