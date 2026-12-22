#ifndef FEATHEROS_LIBC_POLL_H
#define FEATHEROS_LIBC_POLL_H

#include <signal.h>
#include <sys/cdefs.h>
#include <time.h>

typedef unsigned long nfds_t;

struct pollfd
{
    int fd;
    short events;
    short revents;
};

// Linux's values. POLLPRI is accepted and never reported. POLLERR, POLLHUP and POLLNVAL are
// reported without being asked for.
#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020
#define POLLRDNORM POLLIN
#define POLLWRNORM POLLOUT

__BEGIN_DECLS

// At most 64 descriptors. A negative timeout waits until a descriptor is ready.
int poll(struct pollfd* descriptors, nfds_t count, int timeout);
// poll with a timespec timeout (null waits for good) and a signal mask that is in force during the
// wait. FeatherOS: the mask is set and put back around a plain poll, not atomically, so a signal
// that arrives between the two steps is not seen until the next call.
int ppoll(struct pollfd* descriptors, nfds_t count, const struct timespec* timeout,
          const sigset_t* mask);

__END_DECLS

#endif
