#include "check.h"
#include <chrono>

TEST_MAIN("chrono_basic")
{
    using namespace std::chrono;
    auto a = steady_clock::now();
    auto b = steady_clock::now();
    CHECK(b >= a);
    milliseconds ms(1500);
    CHECK(duration_cast<seconds>(ms).count() == 1);
    CHECK((seconds(2) + ms).count() == 3500);
    auto sys = system_clock::now();
    CHECK(sys.time_since_epoch().count() > 0);
    duration<double> d(0.25);
    CHECK(duration_cast<milliseconds>(d).count() == 250);
    using namespace std::chrono_literals;
    CHECK((2h + 30min) == 150min);
    year_month_day ymd{year{2024}, month{2}, day{29}};
    CHECK(ymd.ok());
    CHECK(sys_days{ymd}.time_since_epoch().count() == 19782);
}
