#include "libc/clock_ticks.h"
#include "libc/lock.h"
#include "libc/syscall_result.h"
#include "libc/time_format.h"
#include "libc/tz.h"
#include "user/calendar.h"
#include "user/syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace
{

constexpr int64_t SecondsPerDay = 86400;
constexpr uint64_t NanosecondsPerSecond = 1000000000;
// The first clock() call, in CLOCK_MONOTONIC nanoseconds; 0 until then.
uint64_t clock_base = 0;
// Both clocks advance by the kernel's 100 Hz timer ticks.
constexpr long ClockResolutionNanoseconds = 10000000;

struct tm shared_time;
char shared_text[32];

constexpr char ZoneDirectory[] = "/system/zoneinfo/";
constexpr char ZoneNameFile[] = "/etc/timezone";
constexpr size_t SpecCapacity = FeatherOS::LibC::Tz::MaxFooterBytes + 1;

constinit FeatherOS::LibC::Lock zone_lock;
constinit FeatherOS::LibC::Tz::Zone zone GUARDED_BY(zone_lock);
bool zone_ready GUARDED_BY(zone_lock) = false;
// The TZ value the zone was built from; zone_from_env is false when TZ was unset.
bool zone_from_env GUARDED_BY(zone_lock) = false;
char zone_key[SpecCapacity] GUARDED_BY(zone_lock) = "";

char standard_name[FeatherOS::LibC::Tz::AbbreviationCapacity] = "UTC";
char daylight_name[FeatherOS::LibC::Tz::AbbreviationCapacity] = "UTC";

bool ReadZoneFile(const char* name) REQUIRES(zone_lock)
{
    char path[sizeof(ZoneDirectory) + 64];
    size_t length = 0;
    for (const char* at = ZoneDirectory; *at != '\0'; ++at)
    {
        path[length++] = *at;
    }
    for (const char* at = name; *at != '\0'; ++at)
    {
        path[length++] = *at;
    }
    path[length] = '\0';
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return false;
    }
    uint8_t bytes[FeatherOS::LibC::Tz::MaxFileBytes + 1];
    size_t size = 0;
    for (;;)
    {
        const ssize_t got = read(descriptor, bytes + size, sizeof(bytes) - size);
        if (got <= 0)
        {
            break;
        }
        size += static_cast<size_t>(got);
    }
    close(descriptor);
    return size <= FeatherOS::LibC::Tz::MaxFileBytes && zone.ParseFile(bytes, size);
}

void UseSpec(const char* spec) REQUIRES(zone_lock)
{
    zone.SetUtc();
    const bool colon = spec[0] == ':';
    if (colon)
    {
        ++spec;
    }
    if (spec[0] == '\0')
    {
        return;
    }
    if (FeatherOS::LibC::Tz::ValidZoneName(spec) && ReadZoneFile(spec))
    {
        return;
    }
    if (!colon && zone.ParsePosix(spec))
    {
        return;
    }
    zone.SetUtc();
}

void ReadSystemZone(char (&spec)[SpecCapacity])
{
    spec[0] = '\0';
    const int descriptor = open(ZoneNameFile, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return;
    }
    const ssize_t got = read(descriptor, spec, sizeof(spec) - 1);
    close(descriptor);
    size_t length = got > 0 ? static_cast<size_t>(got) : 0;
    for (size_t index = 0; index < length; ++index)
    {
        if (spec[index] == '\n' || spec[index] == '\r')
        {
            length = index;
            break;
        }
    }
    while (length > 0 && (spec[length - 1] == ' ' || spec[length - 1] == '\t'))
    {
        --length;
    }
    spec[length] = '\0';
}

void CopyText(char* to, const char* from, size_t capacity)
{
    size_t index = 0;
    for (; index + 1 < capacity && from[index] != '\0'; ++index)
    {
        to[index] = from[index];
    }
    to[index] = '\0';
}

void EnsureZone(bool force) REQUIRES(zone_lock)
{
    const char* environment = getenv("TZ");
    if (!force && zone_ready &&
        (environment != nullptr ? zone_from_env && strncmp(environment, zone_key, SpecCapacity) == 0
                                : !zone_from_env))
    {
        return;
    }
    zone_ready = true;
    zone_from_env = environment != nullptr;
    if (environment != nullptr)
    {
        CopyText(zone_key, environment, sizeof(zone_key));
        UseSpec(zone_key);
    }
    else
    {
        char spec[SpecCapacity];
        ReadSystemZone(spec);
        zone_key[0] = '\0';
        UseSpec(spec);
    }
    CopyText(standard_name, zone.StandardName(), sizeof(standard_name));
    CopyText(daylight_name, zone.DaylightName()[0] != '\0' ? zone.DaylightName() : standard_name,
             sizeof(daylight_name));
    tzname[0] = standard_name;
    tzname[1] = daylight_name;
    timezone = -static_cast<long>(zone.StandardOffset());
    daylight = zone.DaylightName()[0] != '\0' ? 1 : 0;
}

// Seconds as if the fields were UTC, with the month overflow normalized; false before 1970.
bool CalendarSeconds(const struct tm* time, time_t* result)
{
    int64_t year = static_cast<int64_t>(time->tm_year) + 1900 + time->tm_mon / 12;
    int64_t month = time->tm_mon % 12;
    if (month < 0)
    {
        month += 12;
        --year;
    }
    if (year < 1970)
    {
        errno = EOVERFLOW;
        return false;
    }
    const auto days = static_cast<int64_t>(FeatherOS::User::DaysFromCivil(
                          static_cast<uint32_t>(year), static_cast<uint32_t>(month + 1), 1)) +
                      time->tm_mday - 1;
    const time_t seconds = days * SecondsPerDay + static_cast<int64_t>(time->tm_hour) * 3600 +
                           static_cast<int64_t>(time->tm_min) * 60 + time->tm_sec;
    if (seconds < 0)
    {
        errno = EOVERFLOW;
        return false;
    }
    *result = seconds;
    return true;
}

bool FormatUsesZone(const char* format)
{
    for (; *format != '\0'; ++format)
    {
        if (*format == '%' && format[1] != '\0')
        {
            ++format;
            if (*format == 'z' || *format == 'Z')
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

char* tzname[2] = {standard_name, daylight_name};
long timezone = 0;
int daylight = 0;

void tzset(void)
{
    const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(zone_lock);
    EnsureZone(true);
}

time_t time(time_t* result)
{
    const uint64_t nanoseconds = FeatherOS::User::ReadClock();
    if (FeatherOS::User::IsSyscallError(nanoseconds))
    {
        errno = EIO;
        return -1;
    }
    const uint64_t seconds = nanoseconds / NanosecondsPerSecond;
    if (result != nullptr)
    {
        *result = static_cast<time_t>(seconds);
    }
    return static_cast<time_t>(seconds);
}

struct tm* gmtime_r(const time_t* seconds, struct tm* result)
{
    if (*seconds < 0)
    {
        errno = EOVERFLOW;
        return nullptr;
    }
    const auto unix_seconds = static_cast<uint64_t>(*seconds);
    const FeatherOS::User::CalendarTime calendar =
        FeatherOS::User::CalendarFromUnixSeconds(unix_seconds);
    result->tm_sec = static_cast<int>(calendar.second);
    result->tm_min = static_cast<int>(calendar.minute);
    result->tm_hour = static_cast<int>(calendar.hour);
    result->tm_mday = static_cast<int>(calendar.day);
    result->tm_mon = static_cast<int>(calendar.month) - 1;
    result->tm_year = static_cast<int>(calendar.year) - 1900;
    result->tm_wday = static_cast<int>(FeatherOS::User::WeekdayFromUnixSeconds(unix_seconds));
    result->tm_yday = static_cast<int>(unix_seconds / SecondsPerDay -
                                       FeatherOS::User::DaysFromCivil(calendar.year, 1, 1));
    result->tm_isdst = 0;
    return result;
}

struct tm* gmtime(const time_t* seconds)
{
    return gmtime_r(seconds, &shared_time);
}

struct tm* localtime_r(const time_t* seconds, struct tm* result)
{
    FeatherOS::LibC::Tz::Local local;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(zone_lock);
        EnsureZone(false);
        local = zone.At(*seconds);
    }
    const time_t shifted = *seconds + local.offset;
    if (gmtime_r(&shifted, result) == nullptr)
    {
        return nullptr;
    }
    result->tm_isdst = local.dst ? 1 : 0;
    return result;
}

struct tm* localtime(const time_t* seconds)
{
    return localtime_r(seconds, &shared_time);
}

time_t timegm(struct tm* time)
{
    time_t seconds = 0;
    if (!CalendarSeconds(time, &seconds))
    {
        return -1;
    }
    gmtime_r(&seconds, time);
    return seconds;
}

time_t mktime(struct tm* time)
{
    time_t local = 0;
    if (!CalendarSeconds(time, &local))
    {
        return -1;
    }
    time_t utc = 0;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(zone_lock);
        EnsureZone(false);
        utc = zone.FromLocal(local, time->tm_isdst);
    }
    if (utc < 0 || localtime_r(&utc, time) == nullptr)
    {
        errno = EOVERFLOW;
        return -1;
    }
    return utc;
}

size_t strftime(char* buffer, size_t size, const char* format, const struct tm* time)
{
    if (!FormatUsesZone(format))
    {
        return FeatherOS::LibC::FormatTime(buffer, size, format, *time);
    }
    // POSIX: the zone of a broken-down time is the one tm_isdst names, in the process's zone.
    char name[FeatherOS::LibC::Tz::AbbreviationCapacity];
    long offset = 0;
    {
        time_t local = 0;
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(zone_lock);
        EnsureZone(false);
        if (CalendarSeconds(time, &local))
        {
            const FeatherOS::LibC::Tz::Local at = zone.At(zone.FromLocal(local, time->tm_isdst));
            offset = at.offset;
            CopyText(name, at.abbreviation, sizeof(name));
        }
        else
        {
            CopyText(name, zone.StandardName(), sizeof(name));
            offset = zone.StandardOffset();
        }
    }
    const FeatherOS::LibC::TimeFormatDetail::ZoneText text{name, offset};
    return FeatherOS::LibC::FormatTime(buffer, size, format, *time, text);
}

// The fixed format asctime has always had, as "Sun Sep 16 01:03:52 1973\n".
char* asctime(const struct tm* time)
{
    FeatherOS::LibC::FormatTime(shared_text, sizeof(shared_text), "%a %b %e %H:%M:%S %Y\n", *time);
    return shared_text;
}

char* ctime(const time_t* seconds)
{
    struct tm calendar;
    // ctime is defined as asctime(localtime()).
    // NOLINTNEXTLINE(bugprone-unsafe-functions)
    return localtime_r(seconds, &calendar) == nullptr ? nullptr : asctime(&calendar);
}

int clock_gettime(clockid_t clock, struct timespec* result)
{
    if (clock == CLOCK_REALTIME)
    {
        const uint64_t nanoseconds = FeatherOS::User::ReadClock();
        if (FeatherOS::User::IsSyscallError(nanoseconds))
        {
            errno = EIO;
            return -1;
        }
        *result = {static_cast<time_t>(nanoseconds / NanosecondsPerSecond),
                   static_cast<long>(nanoseconds % NanosecondsPerSecond)};
        return 0;
    }
    if (clock == CLOCK_MONOTONIC)
    {
        const uint64_t nanoseconds = FeatherOS::User::ReadMonotonic();
        if (FeatherOS::User::IsSyscallError(nanoseconds))
        {
            errno = EIO;
            return -1;
        }
        *result = {static_cast<time_t>(nanoseconds / NanosecondsPerSecond),
                   static_cast<long>(nanoseconds % NanosecondsPerSecond)};
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int clock_getres(clockid_t clock, struct timespec* resolution)
{
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)
    {
        errno = EINVAL;
        return -1;
    }
    if (resolution != nullptr)
    {
        *resolution = {0, clock == CLOCK_MONOTONIC ? 1 : ClockResolutionNanoseconds};
    }
    return 0;
}

int clock_settime(clockid_t clock, const struct timespec* time)
{
    if (clock != CLOCK_REALTIME)
    {
        errno = EINVAL;
        return -1;
    }
    if (time->tv_sec < 0 || time->tv_nsec < 0 ||
        time->tv_nsec >= static_cast<long>(NanosecondsPerSecond) ||
        static_cast<uint64_t>(time->tv_sec) > UINT64_MAX / 2 / NanosecondsPerSecond)
    {
        errno = EINVAL;
        return -1;
    }
    const uint64_t nanoseconds = static_cast<uint64_t>(time->tv_sec) * NanosecondsPerSecond +
                                 static_cast<uint64_t>(time->tv_nsec);
    return FeatherOS::LibC::Check<int>(FeatherOS::User::SetClock(nanoseconds));
}

int nanosleep(const struct timespec* duration, struct timespec* remaining)
{
    if (duration->tv_sec < 0 || duration->tv_nsec < 0 || duration->tv_nsec > 999999999)
    {
        errno = EINVAL;
        return -1;
    }
    // The kernel sleeps in whole ticks from the next one, so a sleep can end up to a tick before
    // the monotonic clock says the time is up: sleep again for what is left, rounded up to whole
    // milliseconds, at most a day per syscall. A sleep of centuries is the same as forever.
    constexpr uint64_t MaximumStep = 86400 * 1000;
    constexpr uint64_t NanosecondsPerMillisecond = 1000000;
    constexpr uint64_t MaximumSeconds = 10000000000;
    const uint64_t seconds = static_cast<uint64_t>(duration->tv_sec) < MaximumSeconds
                                 ? static_cast<uint64_t>(duration->tv_sec)
                                 : MaximumSeconds;
    const uint64_t requested =
        seconds * NanosecondsPerSecond + static_cast<uint64_t>(duration->tv_nsec);
    const uint64_t start = FeatherOS::User::ReadMonotonic();
    uint64_t left = requested;
    while (left > 0)
    {
        uint64_t step = (left + NanosecondsPerMillisecond - 1) / NanosecondsPerMillisecond;
        step = step < MaximumStep ? step : MaximumStep;
        const bool interrupted =
            FeatherOS::User::Sleep(step) == FeatherOS::User::SyscallErrorInterrupted;
        const uint64_t now = FeatherOS::User::ReadMonotonic();
        if (FeatherOS::User::IsSyscallError(start) || FeatherOS::User::IsSyscallError(now))
        {
            const uint64_t step_nanoseconds = step * NanosecondsPerMillisecond;
            left = left > step_nanoseconds ? left - step_nanoseconds : 0;
        }
        else
        {
            const uint64_t elapsed = now - start;
            left = elapsed >= requested ? 0 : requested - elapsed;
        }
        if (interrupted)
        {
            if (remaining != nullptr)
            {
                *remaining = {static_cast<time_t>(left / NanosecondsPerSecond),
                              static_cast<long>(left % NanosecondsPerSecond)};
            }
            errno = EINTR;
            return -1;
        }
    }
    if (remaining != nullptr)
    {
        *remaining = {0, 0};
    }
    return 0;
}

clock_t clock(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return static_cast<clock_t>(-1);
    }
    const uint64_t nanoseconds = static_cast<uint64_t>(now.tv_sec) * NanosecondsPerSecond +
                                 static_cast<uint64_t>(now.tv_nsec);
    uint64_t base = 0;
    __atomic_compare_exchange_n(&clock_base, &base, nanoseconds + 1, false, __ATOMIC_RELAXED,
                                __ATOMIC_RELAXED);
    return static_cast<clock_t>(FeatherOS::LibC::ElapsedMicroseconds(
        nanoseconds, __atomic_load_n(&clock_base, __ATOMIC_RELAXED) - 1));
}
