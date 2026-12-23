#include "check.h"
#include <functional>
#include <vector>

static int Twice(int x) { return 2 * x; }

TEST_MAIN("function_bind")
{
    std::function<int(int)> f = Twice;
    CHECK(f(4) == 8);
    int k = 3;
    f = [k](int x) { return x + k; };
    CHECK(f(4) == 7);
    auto b = std::bind(std::plus<int>(), std::placeholders::_1, 10);
    CHECK(b(5) == 15);
    std::function<void()> empty;
    CHECK(!empty);
    std::vector<std::function<int()>> fs;
    for (int i = 0; i < 3; i++)
        fs.push_back([i] { return i * i; });
    CHECK(fs[2]() == 4);
    auto r = std::ref(k);
    r.get() = 9;
    CHECK(k == 9);
    CHECK(std::invoke(Twice, 5) == 10);
    std::function<int(int)> fib = [&](int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); };
    CHECK(fib(10) == 55);
}
