#include <catch2/catch_test_macros.hpp>

#include "libcxx/include/algorithm"
#include "libcxx/include/iterator"
#include "libcxx/include/ranges"

#include <forward_list>
#include <list>
#include <string>
#include <type_traits>
#include <vector>

namespace
{

namespace fstd = featheros_std;
namespace views = fstd::views;

template <class R> std::vector<int> Collect(R&& range)
{
    std::vector<int> out;
    for (auto&& element : range)
    {
        out.push_back(static_cast<int>(element));
    }
    return out;
}

constexpr bool IsEven(int value)
{
    return value % 2 == 0;
}

static_assert(fstd::ranges::view<fstd::ranges::iota_view<int>>);
static_assert(fstd::ranges::random_access_range<fstd::ranges::iota_view<int, int>>);
static_assert(fstd::ranges::view<fstd::ranges::subrange<int*>>);
static_assert(fstd::ranges::view<fstd::ranges::ref_view<std::vector<int>>>);
static_assert(fstd::ranges::view<fstd::ranges::owning_view<std::vector<int>>>);
static_assert(fstd::ranges::borrowed_range<fstd::ranges::subrange<int*>>);
static_assert(fstd::ranges::sized_range<fstd::ranges::subrange<int*>>);
static_assert(fstd::input_iterator<fstd::counted_iterator<int*>>);
static_assert(fstd::random_access_iterator<fstd::counted_iterator<int*>>);

} // namespace

TEST_CASE("ranges: filter and transform with the pipe", "[libcxx][ranges]")
{
    std::vector<int> values{1, 2, 3, 4, 5, 6};
    auto evens = values | views::filter(IsEven);
    CHECK(Collect(evens) == std::vector<int>{2, 4, 6});

    auto squares = values | views::transform([](int x) { return x * x; });
    CHECK(Collect(squares) == std::vector<int>{1, 4, 9, 16, 25, 36});
    CHECK(squares.size() == 6);
    CHECK(squares[2] == 9);

    const auto& constSquares = squares;
    CHECK(*constSquares.begin() == 1);

    auto both = values | views::filter(IsEven) | views::transform([](int x) { return x * 10; });
    CHECK(Collect(both) == std::vector<int>{20, 40, 60});

    auto composed = views::filter(IsEven) | views::transform([](int x) { return x + 1; });
    CHECK(Collect(values | composed) == std::vector<int>{3, 5, 7});
    CHECK(Collect(views::transform(values, [](int x) { return -x; })).front() == -1);
}

TEST_CASE("ranges: filter walks backward and on lists", "[libcxx][ranges]")
{
    std::list<int> values{1, 2, 3, 4, 5, 6};
    auto evens = values | views::filter(IsEven);
    auto it = evens.end();
    --it;
    CHECK(*it == 6);
    --it;
    CHECK(*it == 4);
    CHECK(Collect(values | views::filter(IsEven) | views::reverse) == std::vector<int>{6, 4, 2});
}

TEST_CASE("ranges: take, drop and reverse", "[libcxx][ranges]")
{
    std::vector<int> values{1, 2, 3, 4, 5, 6};
    auto taken = values | views::take(2);
    CHECK(Collect(taken) == std::vector<int>{1, 2});
    CHECK(taken.size() == 2);
    CHECK(fstd::ranges::distance(taken) == 2);
    CHECK(Collect(values | views::take(100)).size() == 6);

    CHECK(Collect(values | views::drop(4)) == std::vector<int>{5, 6});
    CHECK(Collect(values | views::drop(10)).empty());
    CHECK((values | views::drop(2)).size() == 4);
    CHECK(Collect(values | views::reverse) == std::vector<int>{6, 5, 4, 3, 2, 1});
    CHECK(Collect(values | views::reverse | views::take(2)) == std::vector<int>{6, 5});

    std::forward_list<int> chain{1, 2, 3, 4};
    CHECK(Collect(chain | views::take(3)) == std::vector<int>{1, 2, 3});
    CHECK(Collect(chain | views::drop(3)) == std::vector<int>{4});

    auto lazy = values | views::filter(IsEven) | views::take(2);
    CHECK(Collect(lazy) == std::vector<int>{2, 4});
}

TEST_CASE("ranges: iota", "[libcxx][ranges]")
{
    CHECK(Collect(views::iota(0, 5)) == std::vector<int>{0, 1, 2, 3, 4});
    CHECK(Collect(views::iota(3) | views::take(3)) == std::vector<int>{3, 4, 5});
    CHECK(views::iota(2, 9).size() == 7);
    CHECK(views::iota(-3, 3).size() == 6);
    auto five = views::iota(0u, 5u);
    CHECK(five.size() == 5);
    CHECK(five.begin()[3] == 3);
    CHECK(five.end() - five.begin() == 5);
    CHECK(Collect(views::iota(0, 10) | views::filter(IsEven) | views::transform([](int x) {
                      return x * x;
                  })) == std::vector<int>{0, 4, 16, 36, 64});
    CHECK(views::iota(4, 4).empty());
}

TEST_CASE("ranges: all, ref_view, owning_view and subrange", "[libcxx][ranges]")
{
    std::vector<int> values{1, 2, 3};
    auto ref = views::all(values);
    CHECK(Collect(ref) == values);
    CHECK(&ref.base() == &values);
    CHECK(ref.size() == 3);
    CHECK(ref.front() == 1);
    CHECK(ref.back() == 3);
    CHECK(ref[1] == 2);
    CHECK(ref.data() == values.data());

    auto owned = views::all(std::vector<int>{7, 8});
    CHECK(Collect(owned) == std::vector<int>{7, 8});
    CHECK(owned.size() == 2);

    fstd::ranges::subrange sub(values.begin() + 1, values.end());
    CHECK(Collect(sub) == std::vector<int>{2, 3});
    CHECK(sub.size() == 2);
    CHECK(!sub.empty());
    CHECK(sub.next().front() == 3);
    CHECK(Collect(fstd::ranges::subrange(values)) == values);

    std::forward_list<int> chain{1, 2, 3};
    fstd::ranges::subrange counted(chain.begin(), chain.end(), 3);
    CHECK(counted.size() == 3);
    CHECK(Collect(counted.next()) == std::vector<int>{2, 3});
    CHECK(counted.next().size() == 2);
}

TEST_CASE("ranges: iterator operations", "[libcxx][ranges]")
{
    std::vector<int> values{1, 2, 3, 4, 5};
    auto it = values.begin();
    fstd::ranges::advance(it, 2);
    CHECK(*it == 3);
    CHECK(fstd::ranges::advance(it, 10, values.end()) == 10 - 3);
    CHECK(it == values.end());
    CHECK(*fstd::ranges::prev(values.end()) == 5);
    CHECK(*fstd::ranges::next(values.begin(), 3) == 4);
    CHECK(fstd::ranges::next(values.begin(), 99, values.end()) == values.end());
    CHECK(fstd::ranges::distance(values.begin(), values.end()) == 5);

    fstd::counted_iterator counted(values.begin(), 2);
    CHECK(*counted == 1);
    ++counted;
    CHECK(counted.count() == 1);
    ++counted;
    CHECK(counted == fstd::default_sentinel);
}

TEST_CASE("ranges: algorithms", "[libcxx][ranges][algorithm]")
{
    std::vector<int> values{5, 3, 1, 4, 2};
    CHECK(*fstd::ranges::find(values, 4) == 4);
    CHECK(fstd::ranges::find(values, 9) == values.end());
    CHECK(*fstd::ranges::find_if(values, IsEven) == 4);
    CHECK(*fstd::ranges::find_if_not(values, IsEven) == 5);
    CHECK(fstd::ranges::count(values, 3) == 1);
    CHECK(fstd::ranges::count_if(values, IsEven) == 2);
    CHECK(fstd::ranges::any_of(values, IsEven));
    CHECK(!fstd::ranges::all_of(values, IsEven));
    CHECK(fstd::ranges::none_of(values, [](int x) { return x > 5; }));
    CHECK(*fstd::ranges::min_element(values) == 1);
    CHECK(*fstd::ranges::max_element(values) == 5);
    CHECK(*fstd::ranges::max_element(values, fstd::greater<int>()) == 1);

    int total = 0;
    auto done = fstd::ranges::for_each(values, [&](int x) { total += x; });
    CHECK(total == 15);
    CHECK(done.in == values.end());

    std::vector<int> copy(5);
    auto result = fstd::ranges::copy(values, copy.begin());
    CHECK(copy == values);
    CHECK(result.out == copy.end());

    fstd::ranges::sort(values);
    CHECK(values == std::vector<int>{1, 2, 3, 4, 5});
    fstd::ranges::sort(values, fstd::greater<int>());
    CHECK(values == std::vector<int>{5, 4, 3, 2, 1});

    struct Item
    {
        std::string name;
        int rank;
    };
    std::vector<Item> items{{"c", 3}, {"a", 1}, {"b", 2}};
    fstd::ranges::sort(items, {}, &Item::rank);
    CHECK(items[0].name == "a");
    CHECK(items[2].name == "c");
    CHECK(fstd::ranges::find(items, 2, &Item::rank)->name == "b");
    CHECK(fstd::ranges::max_element(items, {}, &Item::rank)->name == "c");

    auto evens = values | views::filter(IsEven);
    CHECK(fstd::ranges::count(evens, 4) == 1);
    CHECK(fstd::ranges::any_of(views::iota(0, 10), [](int x) { return x == 9; }));
    static_assert(
        std::is_same_v<decltype(fstd::ranges::find(std::vector<int>{1, 2}, 2)), fstd::dangling>);
}
