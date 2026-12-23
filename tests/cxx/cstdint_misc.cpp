#include "check.h"
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <csetjmp>

TEST_MAIN("cstdint_misc")
{
    CHECK(sizeof(int64_t) == 8 && sizeof(std::size_t) == 8);
    CHECK(INT_MAX == 2147483647);
    errno = 0;
    CHECK(std::strtol("999999999999999999999", nullptr, 10) == LONG_MAX && errno == ERANGE);
    int *p = static_cast<int *>(std::calloc(4, sizeof(int)));
    CHECK(p[3] == 0);
    std::free(p);
    std::jmp_buf jb;
    if (setjmp(jb) == 0)
        std::longjmp(jb, 1);
    else
        CHECK(true);
    assert(true);
}
