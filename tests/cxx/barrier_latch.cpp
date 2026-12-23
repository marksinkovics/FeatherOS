#include "check.h"
#include <barrier>
#include <latch>
#include <semaphore>
#include <thread>

TEST_MAIN("barrier_latch")
{
    std::latch l(2);
    std::thread a([&] { l.count_down(); });
    std::thread b([&] { l.count_down(); });
    l.wait();
    a.join();
    b.join();
    std::counting_semaphore<4> s(1);
    s.acquire();
    CHECK(!s.try_acquire());
    s.release();
    CHECK(s.try_acquire());
}
