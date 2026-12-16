#include "user/desktop/shell/status.h"

#include <stdio.h>
#include <time.h>

#include <algorithm>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

#ifdef FEATHEROS_HOST_TEST
namespace
{
int64_t (*host_zone)(int64_t) = nullptr;
} // namespace

void SetHostZone(int64_t (*zone)(int64_t epoch_seconds))
{
    host_zone = zone;
}
#endif

namespace
{
// When ZoneSeconds last called tzset.
[[maybe_unused]] int64_t checked = -1;
} // namespace

bool ReloadZone(int64_t epoch_seconds)
{
    static int64_t offset = 0;
#ifndef FEATHEROS_HOST_TEST
    checked = -1;
#endif
    const int64_t now = ZoneSeconds(epoch_seconds) - epoch_seconds;
    const bool changed = now != offset;
    offset = now;
    return changed;
}

int64_t ZoneSeconds(int64_t epoch_seconds)
{
#ifdef FEATHEROS_HOST_TEST
    return host_zone != nullptr ? host_zone(epoch_seconds) : epoch_seconds;
#else
    if (checked < 0 || epoch_seconds < checked || epoch_seconds / 60 != checked / 60)
    {
        tzset();
        checked = epoch_seconds;
    }
    const auto now = static_cast<time_t>(epoch_seconds);
    struct tm local;
    if (epoch_seconds < 0 || localtime_r(&now, &local) == nullptr)
    {
        return epoch_seconds;
    }
    return static_cast<int64_t>(timegm(&local));
#endif
}

namespace
{

constexpr int64_t SecondsPerDay = 86400;
constexpr int64_t MillisecondsPerMinute = 60000;
constexpr int64_t AutoLightFrom = 7 * 3600;
constexpr int64_t AutoLightUntil = 19 * 3600;

struct Civil
{
    int64_t year;
    int64_t month; // 1 to 12
    int64_t day;   // 1 to 31
};

// Howard Hinnant's days_from_civil and civil_from_days, for the proleptic Gregorian calendar.
int64_t DaysFromCivil(int64_t year, int64_t month, int64_t day)
{
    year -= month <= 2 ? 1 : 0;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const int64_t year_of_era = year - era * 400;
    const int64_t day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int64_t day_of_era =
        year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

Civil CivilFromDays(int64_t days)
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int64_t day_of_era = days - era * 146097;
    const int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t shifted = (5 * day_of_year + 2) / 153;
    const int64_t day = day_of_year - (153 * shifted + 2) / 5 + 1;
    const int64_t month = shifted < 10 ? shifted + 3 : shifted - 9;
    return {year_of_era + era * 400 + (month <= 2 ? 1 : 0), month, day};
}

int64_t FloorDivide(int64_t value, int64_t divisor)
{
    const int64_t quotient = value / divisor;
    return quotient * divisor > value ? quotient - 1 : quotient;
}

bool Digits(std::string_view text, size_t at, size_t count, int64_t* value)
{
    int64_t result = 0;
    for (size_t index = at; index < at + count; ++index)
    {
        if (text[index] < '0' || text[index] > '9')
        {
            return false;
        }
        result = result * 10 + (text[index] - '0');
    }
    *value = result;
    return true;
}

bool LeapYear(int64_t year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

} // namespace

namespace
{

struct Parts
{
    int64_t weekday; // 0 Monday
    Civil civil;
    int64_t hour;
    int64_t minute;
};

std::string HourMinute(const Parts& parts, bool twelve_hour)
{
    char text[16];
    if (!twelve_hour)
    {
        snprintf(text, sizeof(text), "%02d:%02d", static_cast<int>(parts.hour),
                 static_cast<int>(parts.minute));
    }
    else
    {
        const int hour = static_cast<int>(parts.hour % 12 == 0 ? 12 : parts.hour % 12);
        snprintf(text, sizeof(text), "%d:%02d %s", hour, static_cast<int>(parts.minute),
                 parts.hour < 12 ? "AM" : "PM");
    }
    return text;
}

Parts PartsOf(int64_t epoch_seconds)
{
    epoch_seconds = ZoneSeconds(epoch_seconds);
    const int64_t days = FloorDivide(epoch_seconds, SecondsPerDay);
    const int64_t second_of_day = epoch_seconds - days * SecondsPerDay;
    // 1970-01-01 was a Thursday, index 3 from Monday.
    return {((days % 7) + 7 + 3) % 7, CivilFromDays(days), second_of_day / 3600,
            second_of_day / 60 % 60};
}

} // namespace

int CpuPercent(const CpuSample& before, const CpuSample& now)
{
    if (now.cpus == 0 || now.uptime_ms <= before.uptime_ms || now.busy_ms < before.busy_ms)
    {
        return -1;
    }
    const uint64_t capacity = (now.uptime_ms - before.uptime_ms) * now.cpus;
    const uint64_t percent = ((now.busy_ms - before.busy_ms) * 100 + capacity / 2) / capacity;
    return static_cast<int>(std::min<uint64_t>(percent, 100));
}

std::string CpuText(int percent)
{
    return percent < 0 ? std::string("--%") : std::to_string(percent) + "%";
}

namespace
{

bool WordNumber(std::string_view word, uint64_t* value)
{
    if (word.empty() || word.size() > 12)
    {
        return false;
    }
    uint64_t number = 0;
    for (const char letter : word)
    {
        if (letter < '0' || letter > '9')
        {
            return false;
        }
        number = number * 10 + static_cast<uint64_t>(letter - '0');
    }
    *value = number;
    return true;
}

std::vector<std::string_view> Words(std::string_view line)
{
    std::vector<std::string_view> words;
    size_t start = 0;
    while (start < line.size())
    {
        const size_t space = std::min(line.find(' ', start), line.size());
        if (space > start)
        {
            words.push_back(line.substr(start, space - start));
        }
        start = space + 1;
    }
    return words;
}

} // namespace

BatteryState ParseBattery(std::string_view text)
{
    BatteryState state;
    uint64_t remaining = 0;
    uint64_t full = 0;
    uint64_t percent_sum = 0;
    uint64_t counted = 0;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::vector<std::string_view> words = Words(text.substr(start, end - start));
        start = end + 1;
        if (words.size() >= 2 && words[0] == "ac")
        {
            state.ac = words[1] == "1";
            continue;
        }
        if (words.empty() || words[0] != "battery")
        {
            continue;
        }
        bool present = false;
        std::string_view mode;
        uint64_t percent = 0;
        uint64_t now = 0;
        uint64_t capacity = 0;
        bool has_percent = false;
        for (size_t index = 1; index + 1 < words.size(); ++index)
        {
            uint64_t number = 0;
            if (words[index] == "present")
            {
                present = words[index + 1] == "1";
            }
            else if (words[index] == "state")
            {
                mode = words[index + 1];
            }
            else if (words[index] == "percent" && WordNumber(words[index + 1], &number))
            {
                percent = std::min<uint64_t>(number, 100);
                has_percent = true;
            }
            else if (words[index] == "remaining_mwh" && WordNumber(words[index + 1], &number))
            {
                now = number;
            }
            else if (words[index] == "full_mwh" && WordNumber(words[index + 1], &number))
            {
                capacity = number;
            }
        }
        if (!present)
        {
            continue;
        }
        state.present = true;
        remaining += now;
        full += capacity;
        if (has_percent)
        {
            percent_sum += percent;
            ++counted;
        }
        if (mode == "discharging")
        {
            state.discharging = true;
        }
        else if (mode == "charging")
        {
            state.charging = true;
        }
    }
    if (!state.present)
    {
        return BatteryState{};
    }
    state.charging = state.charging && !state.discharging;
    if (full > 0)
    {
        state.percent =
            static_cast<int>(std::min<uint64_t>((remaining * 100 + full / 2) / full, 100));
    }
    else if (counted > 0)
    {
        state.percent = static_cast<int>((percent_sum + counted / 2) / counted);
    }
    return state;
}

bool ParseBatteryFixed(std::string_view text, BatteryState* state)
{
    const size_t colon = text.find(':');
    uint64_t percent = 0;
    if (!WordNumber(text.substr(0, colon), &percent) || percent > 100)
    {
        return false;
    }
    BatteryState fixed;
    fixed.present = true;
    fixed.percent = static_cast<int>(percent);
    if (colon != std::string_view::npos)
    {
        const std::string_view mode = text.substr(colon + 1);
        if (mode == "charging")
        {
            fixed.charging = true;
            fixed.ac = true;
        }
        else if (mode == "full")
        {
            fixed.ac = true;
        }
        else if (mode == "discharging")
        {
            fixed.discharging = true;
        }
        else
        {
            return false;
        }
    }
    *state = fixed;
    return true;
}

std::string BatteryText(const BatteryState& state)
{
    return state.percent < 0 ? std::string("--%") : std::to_string(state.percent) + "%";
}

bool BatteryLow(const BatteryState& state)
{
    return state.present && state.percent >= 0 && state.percent <= 15 && state.discharging;
}

BatteryCue BatteryCueOf(const BatteryState& state)
{
    if (!state.present)
    {
        return BatteryCue::None;
    }
    return state.charging ? BatteryCue::Charging
           : state.ac     ? BatteryCue::PluggedIn
                          : BatteryCue::None;
}

std::string BatteryName(const BatteryState& state)
{
    std::string name = "Battery " + BatteryText(state);
    if (state.charging)
    {
        name += ", charging";
    }
    else if (state.ac)
    {
        name += ", plugged in";
    }
    else
    {
        name += ", on battery";
    }
    return name;
}

std::string ClockText(int64_t epoch_seconds, bool twelve_hour)
{
    static const char* const Weekdays[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    static const char* const Months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const Parts parts = PartsOf(epoch_seconds);
    char text[32];
    snprintf(text, sizeof(text), "%s %d %s  ", Weekdays[parts.weekday],
             static_cast<int>(parts.civil.day), Months[parts.civil.month - 1]);
    return text + HourMinute(parts, twelve_hour);
}

std::string ClockTime(int64_t epoch_seconds, bool twelve_hour)
{
    return HourMinute(PartsOf(epoch_seconds), twelve_hour);
}

std::string ClockDate(int64_t epoch_seconds)
{
    static const char* const Weekdays[] = {"Monday", "Tuesday",  "Wednesday", "Thursday",
                                           "Friday", "Saturday", "Sunday"};
    static const char* const Months[] = {"January",   "February", "March",    "April",
                                         "May",       "June",     "July",     "August",
                                         "September", "October",  "November", "December"};
    const Parts parts = PartsOf(epoch_seconds);
    char text[40];
    snprintf(text, sizeof(text), "%s %d %s", Weekdays[parts.weekday],
             static_cast<int>(parts.civil.day), Months[parts.civil.month - 1]);
    return text;
}

bool AutoModeLight(int64_t epoch_seconds)
{
    const int64_t second_of_day =
        epoch_seconds - FloorDivide(epoch_seconds, SecondsPerDay) * SecondsPerDay;
    return second_of_day >= AutoLightFrom && second_of_day < AutoLightUntil;
}

bool ParseClock(std::string_view text, int64_t* epoch_seconds)
{
    if (text.size() != 16 || text[4] != '-' || text[7] != '-' ||
        (text[10] != ' ' && text[10] != 'T') || text[13] != ':')
    {
        return false;
    }
    int64_t year = 0;
    int64_t month = 0;
    int64_t day = 0;
    int64_t hour = 0;
    int64_t minute = 0;
    if (!Digits(text, 0, 4, &year) || !Digits(text, 5, 2, &month) || !Digits(text, 8, 2, &day) ||
        !Digits(text, 11, 2, &hour) || !Digits(text, 14, 2, &minute))
    {
        return false;
    }
    static const int64_t MonthDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1970 || month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59)
    {
        return false;
    }
    const int64_t last = MonthDays[month - 1] + (month == 2 && LeapYear(year) ? 1 : 0);
    if (day > last)
    {
        return false;
    }
    *epoch_seconds = DaysFromCivil(year, month, day) * SecondsPerDay + hour * 3600 + minute * 60;
    return true;
}

int64_t MillisecondsToNextMinute(int64_t epoch_ms)
{
    return MillisecondsPerMinute -
           (epoch_ms - FloorDivide(epoch_ms, MillisecondsPerMinute) * MillisecondsPerMinute);
}

int64_t ClockTimerMilliseconds(int64_t epoch_ms)
{
    return std::max<int64_t>(MillisecondsToNextMinute(epoch_ms), 50);
}

} // namespace FeatherOS::Desktop::Shell
