#ifndef FEATHEROS_USER_AUTH_VERIFIER_H
#define FEATHEROS_USER_AUTH_VERIFIER_H

#include "user/auth/sha256.h"
#include "user/auth/shadow.h"

#include <stddef.h>
#include <stdint.h>

// A password check in slices, for a caller that may not block (M43 1.5).
namespace FeatherOS::User::Auth
{

enum class Verification : uint8_t
{
    Pending,
    Right,
    Wrong,
    // No check is running: Start refused the hash, or it was not called, or the verdict was given.
    Malformed,
};

// After a verdict or Abort every byte of the object is zero.
class Verifier
{
public:
    Verifier();
    ~Verifier();
    Verifier(const Verifier&) = delete;
    Verifier& operator=(const Verifier&) = delete;

    // hash is shadow's field: a "$fp1$" hash, or empty for no password, which only a password of
    // length 0 matches. False for anything else, "*" included. Replaces a running check.
    bool Start(const char* hash, const uint8_t* password, size_t length);
    // At most that many more iterations; Pending until the last. The verdict is given once.
    Verification Step(uint32_t iterations);
    void Abort();

private:
    enum class State : uint8_t
    {
        Idle = 0,
        Hashing,
        Right,
        Wrong,
    };

    Verification Finish(Verification verdict);

    Pbkdf2Block block_;
    uint8_t expected_[HashSize] = {};
    State state_ = State::Idle;
};

} // namespace FeatherOS::User::Auth

#endif
