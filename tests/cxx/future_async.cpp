#include "check.h"
#include <future>

TEST_MAIN("future_async")
{
    auto f = std::async(std::launch::async, [] { return 6 * 7; });
    CHECK(f.get() == 42);
    std::promise<int> p;
    auto fut = p.get_future();
    std::thread t([&] { p.set_value(9); });
    CHECK(fut.get() == 9);
    t.join();
    std::packaged_task<int(int)> task([](int x) { return x + 1; });
    auto r = task.get_future();
    task(4);
    CHECK(r.get() == 5);
}
