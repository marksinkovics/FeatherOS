#include "user/desktop/shell/calendar.h"

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr int64_t SecondsPerDay = 86400;

// Howard Hinnant's days_from_civil and civil_from_days.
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

void YearAndMonthOf(int64_t days, int64_t* year, int32_t* month, int32_t* day)
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int64_t day_of_era = days - era * 146097;
    const int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t shifted = (5 * day_of_year + 2) / 153;
    *day = static_cast<int32_t>(day_of_year - (153 * shifted + 2) / 5 + 1);
    *month = static_cast<int32_t>(shifted < 10 ? shifted + 3 : shifted - 9);
    *year = year_of_era + era * 400 + (*month <= 2 ? 1 : 0);
}

int64_t FloorDivide(int64_t value, int64_t divisor)
{
    const int64_t quotient = value / divisor;
    return quotient * divisor > value ? quotient - 1 : quotient;
}

} // namespace

int32_t CalendarMonth::Weeks() const
{
    return (first + days + 6) / 7;
}

int32_t CalendarMonth::DayAt(int32_t row, int32_t column) const
{
    if (row < 0 || column < 0 || column > 6)
    {
        return 0;
    }
    const int32_t day = row * 7 + column - first + 1;
    return day >= 1 && day <= days ? day : 0;
}

bool IsLeapYear(int64_t year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int32_t DaysInMonth(int64_t year, int32_t month)
{
    static const int32_t Days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
    {
        return 0;
    }
    return Days[month - 1] + (month == 2 && IsLeapYear(year) ? 1 : 0);
}

int32_t WeekdayOf(int64_t year, int32_t month, int32_t day)
{
    // 1970-01-01 was a Thursday, index 3 from Monday.
    const int64_t days = DaysFromCivil(year, month, day);
    return static_cast<int32_t>(((days % 7) + 7 + 3) % 7);
}

CalendarMonth MonthOf(int64_t epoch_seconds)
{
    int64_t year = 0;
    int32_t month = 0;
    int32_t day = 0;
    YearAndMonthOf(FloorDivide(epoch_seconds, SecondsPerDay), &year, &month, &day);
    return {static_cast<int32_t>(year), month, DaysInMonth(year, month), WeekdayOf(year, month, 1),
            day};
}

} // namespace FeatherOS::Desktop::Shell
