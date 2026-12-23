#include "check.h"
#include <random>

TEST_MAIN("random_basic")
{
    std::mt19937 g(42);
    CHECK(g() == 1608637542u);
    std::mt19937_64 g64(1);
    (void)g64();
    std::uniform_int_distribution<int> d(1, 6);
    for (int i = 0; i < 100; i++)
    {
        int v = d(g);
        CHECK(v >= 1 && v <= 6);
    }
    std::uniform_real_distribution<double> r(0.0, 1.0);
    double x = r(g);
    CHECK(x >= 0.0 && x < 1.0);
    std::normal_distribution<double> n(0.0, 1.0);
    (void)n(g);
    std::random_device rd;
    (void)rd();
    std::minstd_rand0 lc(1);
    CHECK(lc() == 16807u);
}
