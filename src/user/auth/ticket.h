#ifndef FEATHEROS_USER_AUTH_TICKET_H
#define FEATHEROS_USER_AUTH_TICKET_H

#include <stddef.h>
#include <stdint.h>

// `sudo`'s tickets (docs/design/security.md 5.9, Q11): /tmp/.auth/<real uid>.<session> holds the
// monotonic time, in milliseconds, of the last right password given on that session's terminal.
// The wall clock plays no part.
namespace FeatherOS::User::Auth
{

constexpr uint64_t TicketLifetimeMilliseconds = 5 * 60 * 1000;
// 20 digits, a newline and the terminator.
constexpr size_t TicketTextSize = 22;

// Writes the time and a newline; returns the length (without the terminator it also writes).
size_t FormatTicket(uint64_t milliseconds, char out[TicketTextSize]);

// Whether a ticket's text stands for the password at `now`: decimal digits and one newline, not
// later than now (a time from before a reboot) and less than the lifetime before it.
bool TicketValid(const char* text, size_t length, uint64_t now);

// "<uid>.<session>", both decimal without leading zeros and the session not 0.
bool ParseTicketName(const char* name, uint32_t* uid, uint64_t* session);

} // namespace FeatherOS::User::Auth

#endif
