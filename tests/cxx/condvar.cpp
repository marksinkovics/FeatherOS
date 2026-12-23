#include "check.h"
#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

TEST_MAIN("condvar")
{
    std::mutex mu;
    std::condition_variable cv;
    std::queue<int> q;
    bool done = false;
    int sum = 0;
    std::thread consumer(
        [&]
        {
            std::unique_lock<std::mutex> lock(mu);
            while (true)
            {
                cv.wait(lock, [&] { return !q.empty() || done; });
                while (!q.empty())
                {
                    sum += q.front();
                    q.pop();
                }
                if (done)
                    break;
            }
        });
    for (int i = 1; i <= 10; i++)
    {
        std::lock_guard<std::mutex> g(mu);
        q.push(i);
        cv.notify_one();
    }
    {
        std::lock_guard<std::mutex> g(mu);
        done = true;
    }
    cv.notify_all();
    consumer.join();
    CHECK(sum == 55);
}
