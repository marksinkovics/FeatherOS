#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>

static_assert(sizeof(pollfd) == sizeof(FeatherOS::User::PollDescriptor));
static_assert(POLLIN == FeatherOS::User::PollReadable && POLLOUT == FeatherOS::User::PollWritable &&
              POLLERR == FeatherOS::User::PollError && POLLHUP == FeatherOS::User::PollHangUp &&
              POLLNVAL == FeatherOS::User::PollInvalid);

// The kernel times out in whole ticks from the next one, which can be a tick before the monotonic
// clock says the time is up, so an empty poll goes back for what is left.
int poll(struct pollfd* descriptors, nfds_t count, int timeout)
{
    constexpr uint64_t NanosecondsPerMillisecond = 1000000;
    auto* kernel_descriptors = reinterpret_cast<FeatherOS::User::PollDescriptor*>(descriptors);
    if (timeout <= 0)
    {
        return FeatherOS::LibC::Check<int>(FeatherOS::User::PollDescriptors(
            kernel_descriptors, count,
            timeout < 0 ? FeatherOS::User::PollForever : static_cast<uint64_t>(timeout)));
    }
    const uint64_t start = FeatherOS::User::ReadMonotonic();
    const uint64_t requested = static_cast<uint64_t>(timeout) * NanosecondsPerMillisecond;
    uint64_t milliseconds = static_cast<uint64_t>(timeout);
    while (true)
    {
        const uint64_t result =
            FeatherOS::User::PollDescriptors(kernel_descriptors, count, milliseconds);
        const uint64_t now = FeatherOS::User::ReadMonotonic();
        if (result != 0 || FeatherOS::User::IsSyscallError(start) ||
            FeatherOS::User::IsSyscallError(now) || now - start >= requested)
        {
            return FeatherOS::LibC::Check<int>(result);
        }
        milliseconds =
            (requested - (now - start) + NanosecondsPerMillisecond - 1) / NanosecondsPerMillisecond;
    }
}

int ppoll(struct pollfd* descriptors, nfds_t count, const struct timespec* timeout,
          const sigset_t* mask)
{
    int milliseconds = -1;
    if (timeout != nullptr)
    {
        if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000)
        {
            errno = EINVAL;
            return -1;
        }
        const long long total =
            static_cast<long long>(timeout->tv_sec) * 1000 + (timeout->tv_nsec + 999999) / 1000000;
        milliseconds = total > 0x7fffffff ? 0x7fffffff : static_cast<int>(total);
    }
    sigset_t previous = 0;
    if (mask != nullptr && sigprocmask(SIG_SETMASK, mask, &previous) != 0)
    {
        return -1;
    }
    const int result = poll(descriptors, count, milliseconds);
    if (mask != nullptr)
    {
        const int saved = errno;
        sigprocmask(SIG_SETMASK, &previous, nullptr);
        errno = saved;
    }
    return result;
}
