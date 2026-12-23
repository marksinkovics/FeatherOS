#include "check.h"
#include <map>
#include <tuple>
#include <utility>

TEST_MAIN("tuple_pair")
{
    auto t = std::make_tuple(1, 2.5, 'c');
    CHECK(std::get<0>(t) == 1 && std::get<2>(t) == 'c');
    auto [a, b, c] = t;
    CHECK(a == 1 && b == 2.5 && c == 'c');
    int x;
    double y;
    std::tie(x, y, std::ignore) = t;
    CHECK(x == 1 && y == 2.5);
    CHECK(std::tuple_size<decltype(t)>::value == 3);
    auto cat = std::tuple_cat(std::make_tuple(1), std::make_tuple(2));
    CHECK(std::get<1>(cat) == 2);
    std::pair<int, int> p{1, 2};
    std::swap(p.first, p.second);
    CHECK(p.first == 2);
    CHECK(std::make_pair(1, 2) < std::make_pair(1, 3));
}
