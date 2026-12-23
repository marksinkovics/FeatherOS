#include "check.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

TEST_MAIN("cctype_cstdio")
{
    CHECK(std::toupper('a') == 'A' && std::isdigit('7'));
    char buf[32];
    std::snprintf(buf, sizeof buf, "%05.1f|%-4d|%s", 3.14159, 7, "z");
    CHECK(std::strcmp(buf, "003.1|7   |z") == 0);
    CHECK(std::strtol("0x1f", nullptr, 16) == 31);
    CHECK(std::atoi("42") == 42);
    std::time_t t = 86400;
    std::tm *g = std::gmtime(&t);
    CHECK(g->tm_mday == 2);
    char tb[32];
    std::strftime(tb, sizeof tb, "%Y-%m-%d", g);
    CHECK(std::strcmp(tb, "1970-01-02") == 0);
    CHECK(std::strstr("haystack", "st") != nullptr);
}
