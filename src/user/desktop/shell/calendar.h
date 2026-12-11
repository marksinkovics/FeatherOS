#ifndef FEATHEROS_USER_DESKTOP_SHELL_CALENDAR_H
#define FEATHEROS_USER_DESKTOP_SHELL_CALENDAR_H

#include <stdint.h>

namespace FeatherOS::Desktop::Shell
{

// The clock popover's month (M42 1.7), Gregorian, in UTC, weeks from Monday.
struct CalendarMonth
{
    int32_t year;
    int32_t month; // 1 to 12
    int32_t days;
    int32_t first; // weekday of the 1st, 0 Monday to 6 Sunday
    int32_t today; // day of the month of the time given, 1 to 31

    // Rows of the grid: 4 to 6.
    int32_t Weeks() const;
    // The day at a cell, 0 for a blank before the 1st or after the last day.
    int32_t DayAt(int32_t row, int32_t column) const;
};

bool IsLeapYear(int64_t year);
// 0 for a month outside 1 to 12.
int32_t DaysInMonth(int64_t year, int32_t month);
// 0 Monday to 6 Sunday, for a valid date of the proleptic Gregorian calendar.
int32_t WeekdayOf(int64_t year, int32_t month, int32_t day);
// The month that holds `epoch_seconds`, which may be before 1970.
CalendarMonth MonthOf(int64_t epoch_seconds);

} // namespace FeatherOS::Desktop::Shell

#endif
