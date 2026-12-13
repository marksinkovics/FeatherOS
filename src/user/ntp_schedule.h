#ifndef FEATHEROS_USER_NTP_SCHEDULE_H
#define FEATHEROS_USER_NTP_SCHEDULE_H

// How often `ntp -r` asks again.
namespace FeatherOS::User::Ntp
{

constexpr unsigned long MinimumRepeatSeconds = 30;
constexpr unsigned long MaximumRepeatSeconds = 86400;
constexpr unsigned long RetrySeconds = 60;

// The -r argument: decimal digits only, from MinimumRepeatSeconds to MaximumRepeatSeconds.
bool ParseRepeat(const char* text, unsigned long* seconds);
// How long to sleep before the next question: the period after a success, RetrySeconds after a
// failure.
unsigned long NextWaitSeconds(unsigned long repeat_seconds, bool synchronized);

} // namespace FeatherOS::User::Ntp

#endif
