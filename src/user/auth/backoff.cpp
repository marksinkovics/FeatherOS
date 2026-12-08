#include "user/auth/backoff.h"

#include "user/auth/attempts.h"

namespace FeatherOS::User::Auth
{

uint64_t Backoff::WaitUntil(uint64_t now) const
{
    return until_ > now ? until_ : now;
}

void Backoff::Wrong(uint64_t now)
{
    if (wrong_ < UINT32_MAX)
    {
        ++wrong_;
    }
    const uint64_t delay =
        wrong_ > FreeGuesses ? uint64_t{DelayBefore(wrong_ - FreeGuesses)} * 1000 : 0;
    until_ = now > UINT64_MAX - delay ? UINT64_MAX : now + delay;
}

void Backoff::Right()
{
    wrong_ = 0;
    until_ = 0;
}

} // namespace FeatherOS::User::Auth
