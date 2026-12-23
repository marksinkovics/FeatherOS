#include "check.h"
#include <algorithm>
#include <random>
#include <string>
#include <vector>

TEST_MAIN("sort_stable_big")
{
    std::vector<std::string> v;
    for (int i = 0; i < 2000; i++)
        v.push_back(std::to_string((i * 7919) % 2003));
    std::sort(v.begin(), v.end());
    CHECK(std::is_sorted(v.begin(), v.end()));
    auto last = std::unique(v.begin(), v.end());
    v.erase(last, v.end());
    CHECK(v.size() == 2000);
    std::nth_element(v.begin(), v.begin() + 10, v.end());
    std::partial_sort(v.begin(), v.begin() + 5, v.end());
    CHECK(v[0] <= v[1]);
    std::vector<int> a{1, 3, 5}, b{2, 4}, m(5);
    std::merge(a.begin(), a.end(), b.begin(), b.end(), m.begin());
    CHECK(m[4] == 5 && m[1] == 2);
    std::vector<int> r;
    std::set_intersection(a.begin(), a.end(), m.begin(), m.end(), std::back_inserter(r));
    CHECK(r.size() == 3);
    std::next_permutation(a.begin(), a.end());
    CHECK(a[2] == 3);
}
