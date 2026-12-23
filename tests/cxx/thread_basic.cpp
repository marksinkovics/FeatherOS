#include "check.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

TEST_MAIN("thread_basic")
{
    std::atomic<int> counter{0};
    std::mutex mu;
    int guarded = 0;
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; i++)
        ts.emplace_back(
            [&]
            {
                for (int k = 0; k < 100; k++)
                {
                    counter++;
                    std::lock_guard<std::mutex> g(mu);
                    guarded++;
                }
            });
    for (auto &t : ts)
        t.join();
    CHECK(counter == 400 && guarded == 400);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(std::this_thread::get_id() != std::thread::id());
    std::thread t([] {});
    CHECK(t.joinable());
    t.join();
    CHECK(!t.joinable());
}
