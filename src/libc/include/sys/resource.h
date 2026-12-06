#ifndef FEATHEROS_LIBC_SYS_RESOURCE_H
#define FEATHEROS_LIBC_SYS_RESOURCE_H

#include <sys/cdefs.h>

__BEGIN_DECLS

typedef unsigned long rlim_t;

#define RLIM_INFINITY (~0UL)
#define RLIMIT_NPROC 6
#define RLIMIT_NOFILE 7

struct rlimit
{
    rlim_t rlim_cur;
    rlim_t rlim_max;
};

// RLIMIT_NOFILE and RLIMIT_NPROC only: EINVAL for any other resource, and from setrlimit for a soft
// limit above the hard one; EPERM for a hard limit above 1024, RLIM_INFINITY included; EFAULT for a
// bad pointer. The NOFILE limits are the process's, shared by its threads and inherited by its
// children.
// RLIMIT_NPROC is FeatherOS's own cap on the caller's children that are alive or not yet waited
// for (posix_spawn fails with ENOMEM at the cap): 16 at start, not inherited. Only a process that
// may change identities can set it above 16, up to 128 (EPERM above that, or for a maximum
// above the ceiling, which getrlimit reports); the maximum is checked and not kept.
int getrlimit(int resource, struct rlimit* limits);
int setrlimit(int resource, const struct rlimit* limits);

__END_DECLS

#endif
