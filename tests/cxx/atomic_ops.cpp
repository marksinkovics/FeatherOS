#include "check.h"
#include <atomic>

TEST_MAIN("atomic_ops")
{
    std::atomic<int> a{1};
    CHECK(a.fetch_add(2) == 1 && a == 3);
    int expected = 3;
    CHECK(a.compare_exchange_strong(expected, 10) && a.load() == 10);
    std::atomic<bool> flag{false};
    CHECK(!flag.exchange(true) && flag);
    std::atomic<long long> big{5};
    big += 7;
    CHECK(big == 12);
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    CHECK(!f.test_and_set() && f.test_and_set());
    int x = 0;
    std::atomic<int *> p{&x};
    CHECK(p.load() == &x);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
