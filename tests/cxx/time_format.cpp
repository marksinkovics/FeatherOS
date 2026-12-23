#include "check.h"
#include <chrono>
#include <format>
#include <iomanip>
#include <sstream>

TEST_MAIN("time_format")
{
    using namespace std::chrono;
    sys_days d = year{2021} / month{3} / day{14};
    CHECK(std::format("{:%Y-%m-%d}", d) == "2021-03-14");
    std::tm tm{};
    std::istringstream in("2020-02-29");
    in >> std::get_time(&tm, "%Y-%m-%d");
    CHECK(tm.tm_year == 120 && tm.tm_mon == 1 && tm.tm_mday == 29);
    std::ostringstream o;
    o << std::put_time(&tm, "%d/%m/%Y");
    CHECK(o.str() == "29/02/2020");
}
