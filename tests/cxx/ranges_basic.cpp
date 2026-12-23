#include "check.h"
#include <algorithm>
#include <ranges>
#include <vector>

TEST_MAIN("ranges_basic")
{
    std::vector<int> v{1, 2, 3, 4, 5, 6};
    auto evens = v | std::views::filter([](int x) { return x % 2 == 0; });
    int sum = 0;
    for (int x : evens)
        sum += x;
    CHECK(sum == 12);
    auto sq = v | std::views::transform([](int x) { return x * x; });
    CHECK(*sq.begin() == 1);
    std::ranges::sort(v, std::greater<int>());
    CHECK(v[0] == 6);
    int n = 0;
    for (int i : std::views::iota(0, 5))
        n += i;
    CHECK(n == 10);
    CHECK(std::ranges::count(v, 3) == 1);
    auto taken = v | std::views::take(2);
    CHECK(std::ranges::distance(taken) == 2);
}
