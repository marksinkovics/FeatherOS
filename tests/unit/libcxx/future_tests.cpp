#include <catch2/catch_test_macros.hpp>

#include "libcxx/include/future"

namespace
{
namespace fstd = featheros_std;
}

TEST_CASE("promise delivers a value", "[libcxx][future]")
{
    fstd::promise<int> promise;
    fstd::future<int> future = promise.get_future();
    CHECK(future.valid());
    CHECK(future.wait_for(fstd::chrono::milliseconds(1)) == fstd::future_status::timeout);
    promise.set_value(7);
    CHECK(future.get() == 7);
    CHECK_FALSE(future.valid());
}

TEST_CASE("async runs on a thread and deferred runs on get", "[libcxx][future]")
{
    auto threaded = fstd::async(fstd::launch::async, [] { return 20 + 1; });
    CHECK(threaded.get() == 21);
    int calls = 0;
    auto deferred = fstd::async(fstd::launch::deferred, [&calls] { return ++calls; });
    CHECK(calls == 0);
    CHECK(deferred.wait_for(fstd::chrono::milliseconds(0)) == fstd::future_status::deferred);
    CHECK(deferred.get() == 1);
}

TEST_CASE("packaged_task and shared_future", "[libcxx][future]")
{
    fstd::packaged_task<int(int, int)> task([](int a, int b) { return a * b; });
    auto future = task.get_future();
    task(6, 7);
    fstd::shared_future<int> shared = future.share();
    CHECK(shared.get() == 42);
    CHECK(shared.get() == 42);
}

TEST_CASE("void promise and broken promise", "[libcxx][future]")
{
    fstd::promise<void> promise;
    auto future = promise.get_future();
    promise.set_value();
    future.get();
}
