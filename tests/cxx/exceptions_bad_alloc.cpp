#include "check.h"
#include <new>
#include <vector>

TEST_MAIN("exceptions_bad_alloc")
{
    bool caught = false;
    try
    {
        volatile size_t huge = ~size_t(0) / 2;
        char *p = new char[huge];
        delete[] p;
    }
    catch (const std::bad_alloc &)
    {
        caught = true;
    }
    CHECK(caught);
    volatile size_t huge2 = ~size_t(0) / 2;
    CHECK(new (std::nothrow) char[huge2] == nullptr);
    try { std::vector<char> v(~size_t(0) / 4); } catch (const std::exception &) { caught = true; }
    CHECK(caught);
}
