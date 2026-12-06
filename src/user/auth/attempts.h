#ifndef FEATHEROS_USER_AUTH_ATTEMPTS_H
#define FEATHEROS_USER_AUTH_ATTEMPTS_H

#include <stddef.h>
#include <stdint.h>

// The guess counter of /tmp/.auth/<real uid> (docs/design/security.md 5.10). A guess is counted
// before it is checked, so one that is killed still counts; a right password clears the count.
// The wait before a guess grows with the wrong ones before it.
namespace FeatherOS::User::Auth
{

constexpr uint32_t FirstDelaySeconds = 1;
constexpr uint32_t MaximumDelaySeconds = 30;
// The text of a count with its newline fits in this many bytes.
constexpr size_t CountTextSize = 12;

// Seconds to wait before a guess when `wrong` guesses went before it and none succeeded: 0, then 1
// doubling to MaximumDelaySeconds.
uint32_t DelayBefore(uint32_t wrong);

// A count is up to 10 decimal digits and one optional newline. Anything else, an empty file
// included, reads as 0 and sets *valid (if given) to false. Counts past 2^32 - 1 saturate.
uint32_t ParseCount(const char* text, size_t length, bool* valid);

// Writes the count and a newline; returns the length (no terminator).
size_t FormatCount(uint32_t count, char out[CountTextSize]);

// The count to store when a guess is about to be checked.
uint32_t CountedBeforeCheck(uint32_t stored);

// Whether name is a ticket of uid in /tmp/.auth: "<uid>.<session>", both decimal without leading
// zeros. The count file "<uid>" and the lock "shadow" are not tickets.
bool IsTicketOf(const char* name, uint32_t uid);

} // namespace FeatherOS::User::Auth

#endif
