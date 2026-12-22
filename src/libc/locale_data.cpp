#include "libc/locale_data.h"

#include <langinfo.h>
#include <string.h>

namespace FeatherOS::LibC
{

namespace
{

constexpr const char* Days[] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                "Thursday", "Friday", "Saturday"};
constexpr const char* AbbreviatedDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr const char* Months[] = {"January",   "February", "March",    "April",
                                  "May",       "June",     "July",     "August",
                                  "September", "October",  "November", "December"};
constexpr const char* AbbreviatedMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

} // namespace

const char* ResolveLocaleName(const char* name)
{
    if (name == nullptr || name[0] == '\0' || strcmp(name, "C") == 0 || strcmp(name, "POSIX") == 0)
    {
        return "C";
    }
    return nullptr;
}

const char* LanguageInformation(int item)
{
    if (item >= DAY_1 && item <= DAY_7)
    {
        return Days[item - DAY_1];
    }
    if (item >= ABDAY_1 && item <= ABDAY_7)
    {
        return AbbreviatedDays[item - ABDAY_1];
    }
    if (item >= MON_1 && item <= MON_12)
    {
        return Months[item - MON_1];
    }
    if (item >= ABMON_1 && item <= ABMON_12)
    {
        return AbbreviatedMonths[item - ABMON_1];
    }
    switch (item)
    {
    case CODESET:
        return "UTF-8";
    case RADIXCHAR:
        return ".";
    case THOUSEP:
        return "";
    case YESEXPR:
        return "^[yY]";
    case NOEXPR:
        return "^[nN]";
    case D_T_FMT:
        return "%a %b %e %H:%M:%S %Y";
    case D_FMT:
        return "%m/%d/%y";
    case T_FMT:
        return "%H:%M:%S";
    case T_FMT_AMPM:
        return "%I:%M:%S %p";
    case AM_STR:
        return "AM";
    case PM_STR:
        return "PM";
    default:
        return "";
    }
}

} // namespace FeatherOS::LibC
