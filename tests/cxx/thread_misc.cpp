#include "check.h"
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <atomic>

thread_local int tls_value = 0;

TEST_MAIN("thread_misc")
{
    std::once_flag once;
    int n = 0;
    std::call_once(once, [&] { n++; });
    std::call_once(once, [&] { n++; });
    CHECK(n == 1);
    std::shared_mutex sm;
    {
        std::shared_lock<std::shared_mutex> a(sm), b(sm);
    }
    std::recursive_mutex rm;
    std::lock_guard<std::recursive_mutex> g1(rm);
    std::lock_guard<std::recursive_mutex> g2(rm);
    tls_value = 5;
    int seen = -1;
    std::thread t([&] { seen = tls_value; tls_value = 9; });
    t.join();
    CHECK(seen == 0 && tls_value == 5);
    std::mutex a, b;
    std::scoped_lock both(a, b);
    CHECK(std::thread::hardware_concurrency() >= 1);
    std::jthread j([] {});
}
