#ifndef FEATHEROS_LIBC_SYS_SELECT_H
#define FEATHEROS_LIBC_SYS_SELECT_H

#include <signal.h>
#include <sys/cdefs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>

#define FD_SETSIZE 64

typedef struct
{
    unsigned long fds_bits[FD_SETSIZE / (8 * sizeof(unsigned long))];
} fd_set;

#define FD_ZERO(set) __builtin_memset((set), 0, sizeof(fd_set))
#define FD_SET(fd, set)                                                                            \
    ((set)->fds_bits[(fd) / (8 * sizeof(unsigned long))] |=                                        \
     1UL << ((fd) % (8 * sizeof(unsigned long))))
#define FD_CLR(fd, set)                                                                            \
    ((set)->fds_bits[(fd) / (8 * sizeof(unsigned long))] &=                                        \
     ~(1UL << ((fd) % (8 * sizeof(unsigned long)))))
#define FD_ISSET(fd, set)                                                                          \
    (((set)->fds_bits[(fd) / (8 * sizeof(unsigned long))] >>                                       \
      ((fd) % (8 * sizeof(unsigned long)))) &                                                      \
     1UL)

__BEGIN_DECLS

// Built on poll: descriptors at or above FD_SETSIZE fail with EINVAL. Exceptional conditions
// (the third set) are never reported. The timeout is not updated.
int select(int count, fd_set* readers, fd_set* writers, fd_set* exceptions,
           struct timeval* timeout);
int pselect(int count, fd_set* readers, fd_set* writers, fd_set* exceptions,
            const struct timespec* timeout, const sigset_t* mask);

__END_DECLS

#endif
