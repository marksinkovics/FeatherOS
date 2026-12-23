#include "check.h"
#include <iostream>

TEST_MAIN("iostream_basic")
{
    std::cout << "cout line " << 1 << std::endl;
    std::cerr << "cerr line\n";
    std::cout << std::flush;
    std::clog << "clog line\n";
    CHECK(std::cout.good());
}
