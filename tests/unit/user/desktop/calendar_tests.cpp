#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/calendar.h"
#include "user/desktop/shell/status.h"

#include <cstdint>
#include <cstdio>
#include <string>

using namespace FeatherOS::Desktop::Shell;

namespace
{

int64_t At(const char* text)
{
    int64_t seconds = 0;
    REQUIRE(ParseClock(text, &seconds));
    return seconds;
}

} // namespace

TEST_CASE("calendar: leap years follow the 4, 100 and 400 rule", "[calendar]")
{
    CHECK(IsLeapYear(2024));
    CHECK(IsLeapYear(2000));
    CHECK(IsLeapYear(2400));
    CHECK_FALSE(IsLeapYear(2026));
    CHECK_FALSE(IsLeapYear(1900));
    CHECK_FALSE(IsLeapYear(2100));
    CHECK(DaysInMonth(2024, 2) == 29);
    CHECK(DaysInMonth(2026, 2) == 28);
    CHECK(DaysInMonth(2100, 2) == 28);
    CHECK(DaysInMonth(2026, 4) == 30);
    CHECK(DaysInMonth(2026, 12) == 31);
    CHECK(DaysInMonth(2026, 0) == 0);
    CHECK(DaysInMonth(2026, 13) == 0);
}

TEST_CASE("calendar: the weekday of the 1st for every month of 2026", "[calendar]")
{
    // Monday is 0.
    const int32_t first[] = {3, 6, 6, 2, 4, 0, 2, 5, 1, 3, 6, 1};
    for (int32_t month = 1; month <= 12; ++month)
    {
        CHECK(WeekdayOf(2026, month, 1) == first[month - 1]);
    }
}

TEST_CASE("calendar: the weekday agrees with the bar's clock text for every day of 2024 and 2026",
          "[calendar]")
{
    static const char* const Names[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    for (const int32_t year : {2024, 2026})
    {
        for (int32_t month = 1; month <= 12; ++month)
        {
            for (int32_t day = 1; day <= DaysInMonth(year, month); ++day)
            {
                char text[20];
                snprintf(text, sizeof(text), "%04d-%02d-%02d 12:00", year, month, day);
                const std::string clock = ClockText(At(text));
                CHECK(clock.substr(0, 3) == Names[WeekdayOf(year, month, day)]);
            }
        }
    }
}

TEST_CASE("calendar: a month's grid has its first and last day in the right cells", "[calendar]")
{
    // November 2026: Sunday the 1st, 30 days, the 30th a Monday.
    const CalendarMonth november = MonthOf(At("2026-11-30 09:41"));
    CHECK(november.year == 2026);
    CHECK(november.month == 11);
    CHECK(november.days == 30);
    CHECK(november.first == 6);
    CHECK(november.today == 30);
    CHECK(november.Weeks() == 6);
    CHECK(november.DayAt(0, 5) == 0);
    CHECK(november.DayAt(0, 6) == 1);
    CHECK(november.DayAt(1, 0) == 2);
    CHECK(november.DayAt(5, 0) == 30);
    CHECK(november.DayAt(5, 1) == 0);
    CHECK(november.DayAt(6, 0) == 0);
    CHECK(november.DayAt(0, 7) == 0);
    CHECK(november.DayAt(-1, 0) == 0);
}

TEST_CASE("calendar: a month fills four to six weeks", "[calendar]")
{
    // February 2027 starts on a Monday and has 28 days: exactly four weeks.
    const CalendarMonth february = MonthOf(At("2027-02-14 00:00"));
    CHECK(february.first == 0);
    CHECK(february.days == 28);
    CHECK(february.Weeks() == 4);
    CHECK(february.DayAt(3, 6) == 28);
    // June 2026 starts on a Monday with 30 days: five weeks.
    CHECK(MonthOf(At("2026-06-01 00:00")).Weeks() == 5);
    // Every month of 2026 and the leap year 2024 fits its days into the weeks it reports.
    for (const char* year : {"2026", "2024"})
    {
        for (int32_t month = 1; month <= 12; ++month)
        {
            char text[20];
            snprintf(text, sizeof(text), "%s-%02d-01 00:00", year, month);
            const CalendarMonth shown = MonthOf(At(text));
            CHECK(shown.Weeks() >= 4);
            CHECK(shown.Weeks() <= 6);
            int32_t cells = 0;
            for (int32_t week = 0; week < shown.Weeks(); ++week)
            {
                for (int32_t column = 0; column < 7; ++column)
                {
                    const int32_t day = shown.DayAt(week, column);
                    if (day != 0)
                    {
                        CHECK(day == ++cells);
                    }
                }
            }
            CHECK(cells == shown.days);
            CHECK(shown.today == 1);
        }
    }
}

TEST_CASE("calendar: the leap day, and the edges of a year", "[calendar]")
{
    const CalendarMonth leap = MonthOf(At("2024-02-29 23:59"));
    CHECK(leap.days == 29);
    CHECK(leap.today == 29);
    CHECK(leap.first == 3);
    CHECK(leap.Weeks() == 5);
    CHECK(MonthOf(At("2026-12-31 23:59")).today == 31);
    CHECK(MonthOf(At("2026-12-31 23:59")).month == 12);
    CHECK(MonthOf(At("2027-01-01 00:00")).month == 1);
    CHECK(MonthOf(At("2027-01-01 00:00")).year == 2027);
    CHECK(MonthOf(0).year == 1970);
    CHECK(MonthOf(0).first == 3);
    CHECK(MonthOf(-1).month == 12);
    CHECK(MonthOf(-1).today == 31);
    CHECK(MonthOf(-1).year == 1969);
}
