#include "check.h"
#include <algorithm>
#include <numeric>
#include <random>
#include <vector>

TEST_MAIN("shuffle")
{
    std::vector<int> v(20);
    std::iota(v.begin(), v.end(), 0);
    std::mt19937 g(7);
    std::shuffle(v.begin(), v.end(), g);
    std::sort(v.begin(), v.end());
    CHECK(v[0] == 0 && v[19] == 19);
    CHECK(std::is_sorted(v.begin(), v.end()));
}
