#ifndef FEATHEROS_LIBC_SYS_RESOURCE_H
#define FEATHEROS_LIBC_SYS_RESOURCE_H

#include <sys/cdefs.h>
#include <sys/time.h>

__BEGIN_DECLS

typedef unsigned long rlim_t;

#define RLIM_INFINITY (~0UL)
#define RLIM_SAVED_MAX RLIM_INFINITY
#define RLIM_SAVED_CUR RLIM_INFINITY
// Linux's numbers.
#define RLIMIT_CPU 0
#define RLIMIT_FSIZE 1
#define RLIMIT_DATA 2
#define RLIMIT_STACK 3
#define RLIMIT_CORE 4
#define RLIMIT_RSS 5
#define RLIMIT_NPROC 6
#define RLIMIT_NOFILE 7
#define RLIMIT_AS 9

struct rlimit
{
    rlim_t rlim_cur;
    rlim_t rlim_max;
};

#define RUSAGE_SELF 0
#define RUSAGE_CHILDREN (-1)

struct rusage
{
    struct timeval ru_utime;
    struct timeval ru_stime;
    long ru_maxrss;
    long ru_ixrss;
    long ru_idrss;
    long ru_isrss;
    long ru_minflt;
    long ru_majflt;
    long ru_nswap;
    long ru_inblock;
    long ru_oublock;
    long ru_msgsnd;
    long ru_msgrcv;
    long ru_nsignals;
    long ru_nvcsw;
    long ru_nivcsw;
};

// RLIMIT_NOFILE and RLIMIT_NPROC: EINVAL from setrlimit for a soft limit above the hard one;
// EPERM for a hard limit above 1024, RLIM_INFINITY included; EFAULT for a bad pointer. The NOFILE
// limits are the process's, shared by its threads and inherited by its children.
// RLIMIT_NPROC is FeatherOS's own cap on the caller's children that are alive or not yet waited
// for (posix_spawn fails with ENOMEM at the cap): 16 at start, not inherited. Only a process that
// may change identities can set it above 16, up to 128 (EPERM above that, or for a maximum
// above the ceiling, which getrlimit reports); the maximum is checked and not kept.
// The other resources above are fixed: RLIMIT_STACK is a thread's stack region less its guard
// page, the rest RLIM_INFINITY, and setrlimit on them fails with EPERM. EINVAL for any other
// resource.
int getrlimit(int resource, struct rlimit* limits);
int setrlimit(int resource, const struct rlimit* limits);
// FeatherOS keeps no usage counts: RUSAGE_SELF and RUSAGE_CHILDREN report zeros, EINVAL for any
// other who.
int getrusage(int who, struct rusage* usage);

__END_DECLS

#endif
