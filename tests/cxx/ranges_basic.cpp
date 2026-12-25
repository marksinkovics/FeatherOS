#include "check.h"
#include <algorithm>
#include <functional>
#include <iterator>
#include <list>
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

    auto composed = std::views::filter([](int x) { return x % 2 == 1; }) |
                    std::views::transform([](int x) { return x * 10; });
    std::vector<int> odd;
    for (int x : v | composed)
        odd.push_back(x);
    CHECK(odd.size() == 3);
    CHECK(odd[0] == 50 && odd[2] == 10);

    std::vector<int> rev;
    for (int x : v | std::views::reverse | std::views::drop(4))
        rev.push_back(x);
    CHECK(rev.size() == 2);
    CHECK(rev[0] == 5 && rev[1] == 6);

    std::list<int> chain{1, 2, 3, 4};
    int first_two = 0;
    for (int x : chain | std::views::take(2))
        first_two += x;
    CHECK(first_two == 3);

    int tail = 0;
    for (int x : std::views::iota(1) | std::views::take(4))
        tail += x;
    CHECK(tail == 10);
    CHECK(std::views::iota(2, 9).size() == 7);

    std::ranges::subrange sub(v.begin() + 1, v.end());
    CHECK(sub.size() == 5);
    CHECK(sub.front() == 5);

    CHECK(*std::ranges::find(v, 4) == 4);
    CHECK(std::ranges::find(v, 99) == v.end());
    CHECK(*std::ranges::find_if(v, [](int x) { return x < 3; }) == 2);
    CHECK(std::ranges::any_of(v, [](int x) { return x == 6; }));
    CHECK(std::ranges::all_of(v, [](int x) { return x > 0; }));
    CHECK(std::ranges::none_of(v, [](int x) { return x > 6; }));
    CHECK(*std::ranges::min_element(v) == 1);
    CHECK(*std::ranges::max_element(v) == 6);
    int total = 0;
    std::ranges::for_each(v, [&](int x) { total += x; });
    CHECK(total == 21);
    std::vector<int> out(6);
    std::ranges::copy(v, out.begin());
    CHECK(out == v);
    std::ranges::sort(out);
    CHECK(out[0] == 1 && out[5] == 6);
}
