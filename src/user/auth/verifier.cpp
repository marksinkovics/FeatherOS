#include "user/auth/verifier.h"

#include <string.h>

namespace FeatherOS::User::Auth
{

Verifier::Verifier()
{
    Abort();
}

Verifier::~Verifier()
{
    Abort();
}

bool Verifier::Start(const char* hash, const uint8_t* password, size_t length)
{
    Abort();
    if (hash[0] == '\0')
    {
        state_ = length == 0 ? State::Right : State::Wrong;
        return true;
    }
    HashParts parts;
    if (!ParseHash(hash, &parts))
    {
        return false;
    }
    if (length > MaximumPasswordLength)
    {
        state_ = State::Wrong;
    }
    else if (block_.Start(password, length, parts.salt, SaltSize, 1, parts.iterations))
    {
        memcpy(expected_, parts.hash, HashSize);
        state_ = State::Hashing;
    }
    SecureZero(&parts, sizeof(parts));
    return state_ != State::Idle;
}

Verification Verifier::Step(uint32_t iterations)
{
    switch (state_)
    {
    case State::Idle:
        return Verification::Malformed;
    case State::Right:
        return Finish(Verification::Right);
    case State::Wrong:
        return Finish(Verification::Wrong);
    case State::Hashing:
        break;
    }
    if (!block_.Run(iterations))
    {
        return Verification::Pending;
    }
    return Finish(Equal(block_.Result(), expected_, HashSize) ? Verification::Right
                                                              : Verification::Wrong);
}

void Verifier::Abort()
{
    block_.Wipe();
    // The padding too, so that "every byte is zero" holds.
    SecureZero(static_cast<void*>(this), sizeof(*this));
}

Verification Verifier::Finish(Verification verdict)
{
    Abort();
    return verdict;
}

} // namespace FeatherOS::User::Auth
