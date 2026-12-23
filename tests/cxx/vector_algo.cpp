#include "check.h"
#include <algorithm>
#include <numeric>
#include <vector>

TEST_MAIN("vector_algo")
{
    std::vector<int> v{5, 3, 9, 1, 7};
    std::sort(v.begin(), v.end());
    CHECK(v.front() == 1 && v.back() == 9);
    CHECK(std::binary_search(v.begin(), v.end(), 7));
    CHECK(std::accumulate(v.begin(), v.end(), 0) == 25);
    std::reverse(v.begin(), v.end());
    CHECK(v[0] == 9);
    auto it = std::find(v.begin(), v.end(), 3);
    CHECK(it != v.end());
    v.erase(it);
    CHECK(v.size() == 4);
    CHECK(std::count_if(v.begin(), v.end(), [](int x) { return x > 4; }) == 3);
    std::vector<int> w(v.size());
    std::transform(v.begin(), v.end(), w.begin(), [](int x) { return x * 2; });
    CHECK(w[0] == 18);
    CHECK(*std::max_element(w.begin(), w.end()) == 18);
    std::stable_sort(w.begin(), w.end(), std::greater<int>());
    CHECK(w.back() == 2);
    auto [lo, hi] = std::minmax_element(v.begin(), v.end());
    CHECK(*lo == 1 && *hi == 9);
    std::rotate(v.begin(), v.begin() + 1, v.end());
    CHECK(v.back() == 9);
    v.erase(std::remove_if(v.begin(), v.end(), [](int x) { return x == 1; }), v.end());
    CHECK(v.size() == 3);
    std::vector<bool> flags(10, false);
    flags[3] = true;
    CHECK(flags[3] && !flags[4]);
}
