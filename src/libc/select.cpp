#include <errno.h>
#include <poll.h>
#include <sys/select.h>

namespace
{

int Wait(int count, fd_set* readers, fd_set* writers, fd_set* exceptions,
         const struct timespec* timeout, const sigset_t* mask)
{
    if (count < 0 || count > FD_SETSIZE)
    {
        errno = EINVAL;
        return -1;
    }
    struct pollfd descriptors[FD_SETSIZE];
    nfds_t used = 0;
    for (int fd = 0; fd < count; ++fd)
    {
        short events = 0;
        if (readers != nullptr && FD_ISSET(fd, readers))
        {
            events |= POLLIN;
        }
        if (writers != nullptr && FD_ISSET(fd, writers))
        {
            events |= POLLOUT;
        }
        if (events != 0)
        {
            descriptors[used++] = {.fd = fd, .events = events, .revents = 0};
        }
    }
    const int ready = ppoll(descriptors, used, timeout, mask);
    if (ready < 0)
    {
        return -1;
    }
    if (readers != nullptr)
    {
        FD_ZERO(readers);
    }
    if (writers != nullptr)
    {
        FD_ZERO(writers);
    }
    if (exceptions != nullptr)
    {
        FD_ZERO(exceptions);
    }
    int total = 0;
    for (nfds_t index = 0; index < used; ++index)
    {
        const struct pollfd& entry = descriptors[index];
        if (entry.revents == 0)
        {
            continue;
        }
        if (entry.revents == POLLNVAL)
        {
            errno = EBADF;
            return -1;
        }
        const bool fail = (entry.revents & (POLLERR | POLLHUP)) != 0;
        if (readers != nullptr && (entry.events & POLLIN) != 0 && (entry.revents & POLLIN || fail))
        {
            FD_SET(entry.fd, readers);
            ++total;
        }
        if (writers != nullptr && (entry.events & POLLOUT) != 0 &&
            (entry.revents & POLLOUT || fail))
        {
            FD_SET(entry.fd, writers);
            ++total;
        }
    }
    return total;
}

} // namespace

int select(int count, fd_set* readers, fd_set* writers, fd_set* exceptions, struct timeval* timeout)
{
    struct timespec limit;
    if (timeout != nullptr)
    {
        limit.tv_sec = timeout->tv_sec;
        limit.tv_nsec = timeout->tv_usec * 1000L;
    }
    return Wait(count, readers, writers, exceptions, timeout != nullptr ? &limit : nullptr,
                nullptr);
}

int pselect(int count, fd_set* readers, fd_set* writers, fd_set* exceptions,
            const struct timespec* timeout, const sigset_t* mask)
{
    return Wait(count, readers, writers, exceptions, timeout, mask);
}
