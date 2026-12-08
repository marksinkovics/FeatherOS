#ifndef FEATHEROS_USER_AUTH_BACKOFF_H
#define FEATHEROS_USER_AUTH_BACKOFF_H

#include <stdint.h>

// The wait between guesses of a long-running checker (M43 1.5). The waits are those of the guess
// counter (attempts.h), started after FreeGuesses wrong ones in a row. Time is in milliseconds.
namespace FeatherOS::User::Auth
{

constexpr uint32_t FreeGuesses = 2;

class Backoff
{
public:
    // The first time at which a guess may be checked: now itself if none has to wait.
    uint64_t WaitUntil(uint64_t now) const;
    void Wrong(uint64_t now);
    void Right();

private:
    uint64_t until_ = 0;
    uint32_t wrong_ = 0;
};

} // namespace FeatherOS::User::Auth

#endif
