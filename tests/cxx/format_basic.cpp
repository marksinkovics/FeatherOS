#include "check.h"
#include <format>
#include <string>

TEST_MAIN("format_basic")
{
    CHECK(std::format("{} {}", 1, "a") == "1 a");
    CHECK(std::format("{:>5}|{:<5}|{:^5}", 1, 2, 3) == "    1|2    |  3  ");
    CHECK(std::format("{:.2f}", 3.14159) == "3.14");
    CHECK(std::format("{:x} {:#b}", 255, 5) == "ff 0b101");
    CHECK(std::format("{:08.3f}", 3.14159) == "0003.142");
    CHECK(std::format("{1}{0}", "a", "b") == "ba");
    CHECK(std::format("{:d}", true) == "1");
    std::string out;
    std::format_to(std::back_inserter(out), "{}-{}", 'a', 2.5);
    CHECK(out == "a-2.5");
}
