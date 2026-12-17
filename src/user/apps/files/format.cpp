#include "user/apps/files/format.h"

#include <stddef.h>
#include <time.h>

namespace FeatherOS::FilesApp
{

namespace
{

std::string Pad(int64_t value, size_t width)
{
    std::string text = std::to_string(value);
    return text.size() >= width ? text : std::string(width - text.size(), '0') + text;
}

#ifdef FEATHEROS_HOST_TEST
int64_t (*host_zone)(int64_t) = nullptr;
#endif

} // namespace

#ifdef FEATHEROS_HOST_TEST
void SetHostZone(int64_t (*zone)(int64_t epoch_seconds))
{
    host_zone = zone;
}
#endif

std::string FormatSize(uint64_t bytes)
{
    if (bytes == 1)
    {
        return "1 byte";
    }
    if (bytes < 1024)
    {
        return std::to_string(bytes) + " bytes";
    }
    static const char* const Units[] = {"KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    uint64_t whole = bytes;
    uint64_t remainder = 0;
    size_t unit = 0;
    for (;; ++unit)
    {
        remainder = whole % 1024;
        whole /= 1024;
        if (whole < 1024 || unit + 1 == sizeof(Units) / sizeof(Units[0]))
        {
            break;
        }
    }
    return std::to_string(whole) + "." + std::to_string(remainder * 10 / 1024) + " " + Units[unit];
}

std::string FormatCount(size_t total, size_t selected)
{
    if (selected > 0)
    {
        return std::to_string(selected) + " of " + std::to_string(total) + " selected";
    }
    return std::to_string(total) + (total == 1 ? " item" : " items");
}

std::string FormatDate(int64_t seconds)
{
    if (seconds < 0)
    {
        return "-";
    }
#ifdef FEATHEROS_HOST_TEST
    seconds = host_zone != nullptr ? host_zone(seconds) : seconds;
#else
    tzset();
    const auto when = static_cast<time_t>(seconds);
    struct tm local;
    if (localtime_r(&when, &local) != nullptr)
    {
        seconds = static_cast<int64_t>(timegm(&local));
    }
#endif
    const int64_t days = seconds / 86400;
    const int64_t of_day = seconds % 86400;
    // Civil date from days since 1970-01-01 (Howard Hinnant's algorithm).
    const int64_t shifted = days + 719468;
    const int64_t era = shifted / 146097;
    const int64_t day_of_era = shifted - era * 146097;
    const int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t mp = (5 * day_of_year + 2) / 153;
    const int64_t day = day_of_year - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);
    return Pad(year, 4) + "-" + Pad(month, 2) + "-" + Pad(day, 2) + " " + Pad(of_day / 3600, 2) +
           ":" + Pad(of_day % 3600 / 60, 2);
}

} // namespace FeatherOS::FilesApp
