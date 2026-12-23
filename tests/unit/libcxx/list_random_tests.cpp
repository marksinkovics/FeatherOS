#include <catch2/catch_test_macros.hpp>

#include "libcxx/include/any"
#include "libcxx/include/forward_list"
#include "libcxx/include/functional"
#include "libcxx/include/list"
#include "libcxx/include/random"

#include <random>

namespace
{

namespace fstd = featheros_std;

TEST_CASE("libcxx random engines match the standard library", "[libcxx][random]")
{
    fstd::mt19937 ours(42);
    std::mt19937 theirs(42);
    for (int i = 0; i < 2000; i++)
        REQUIRE(ours() == theirs());
    fstd::mt19937_64 ours64(7);
    std::mt19937_64 theirs64(7);
    for (int i = 0; i < 1000; i++)
        REQUIRE(ours64() == theirs64());
    fstd::minstd_rand0 lc(1);
    REQUIRE(lc() == 16807u);
}

TEST_CASE("libcxx uniform distributions stay in range", "[libcxx][random]")
{
    fstd::mt19937 g(1);
    fstd::uniform_int_distribution<int> d(-3, 4);
    for (int i = 0; i < 1000; i++)
    {
        int v = d(g);
        REQUIRE(v >= -3);
        REQUIRE(v <= 4);
    }
    fstd::uniform_real_distribution<double> r(2.0, 3.0);
    for (int i = 0; i < 1000; i++)
    {
        double v = r(g);
        REQUIRE(v >= 2.0);
        REQUIRE(v < 3.0);
    }
}

TEST_CASE("libcxx list and forward_list", "[libcxx][list]")
{
    fstd::list<int> l{3, 1, 2};
    l.push_front(0);
    l.push_back(9);
    l.sort();
    REQUIRE(l.front() == 0);
    REQUIRE(l.back() == 9);
    REQUIRE(l.size() == 5);
    l.remove(2);
    REQUIRE(l.size() == 4);
    fstd::forward_list<int> f{1, 2, 3};
    f.push_front(0);
    f.reverse();
    REQUIRE(f.front() == 3);
}

TEST_CASE("libcxx any and bind", "[libcxx][any]")
{
    fstd::any a = 5;
    REQUIRE(fstd::any_cast<int>(a) == 5);
    REQUIRE(fstd::any_cast<int>(&a) != nullptr);
    REQUIRE(fstd::any_cast<double>(&a) == nullptr);
    a = 6;
    auto sub = fstd::bind([](int x, int y) { return x - y; }, fstd::placeholders::_2,
                          fstd::placeholders::_1);
    REQUIRE(sub(1, 10) == 9);
}

} // namespace
