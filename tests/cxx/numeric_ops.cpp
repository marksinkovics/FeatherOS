#include "check.h"
#include <cmath>
#include <numeric>
#include <vector>

TEST_MAIN("numeric_ops")
{
    std::vector<int> v{1, 2, 3, 4};
    CHECK(std::accumulate(v.begin(), v.end(), 1, [](int a, int b) { return a * b; }) == 24);
    std::vector<int> p(4);
    std::partial_sum(v.begin(), v.end(), p.begin());
    CHECK(p[3] == 10);
    CHECK(std::inner_product(v.begin(), v.end(), v.begin(), 0) == 30);
    CHECK(std::gcd(12, 18) == 6 && std::lcm(4, 6) == 12);
    CHECK(std::reduce(v.begin(), v.end()) == 10);
    CHECK(std::transform_reduce(v.begin(), v.end(), v.begin(), 0) == 30);
    CHECK(std::midpoint(2, 8) == 5);
    CHECK(std::abs(std::sqrt(2.0) - 1.41421356) < 1e-6);
    CHECK(std::pow(2.0, 10) == 1024.0);
    CHECK(std::floor(-1.5) == -2.0 && std::round(2.5) == 3.0);
    CHECK(std::isnan(std::nan("")));
    CHECK(std::hypot(3.0, 4.0) == 5.0);
}
