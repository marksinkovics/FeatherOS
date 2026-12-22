#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <forward_list>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#include <stdio.h>

static int checks = 0;
static int failures = 0;
#define CHECK(x)                                                                                   \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(x))                                                                                  \
        {                                                                                          \
            ++failures;                                                                            \
            printf("l1test: FAIL line %d: %s\n", __LINE__, #x);                                    \
        }                                                                                          \
    } while (0)

static int Square(int v)
{
    return v * v;
}
struct Counter
{
    Counter()
    {
        ++constructed;
    }
    static int constructed;
};
int Counter::constructed = 0;
static Counter& LocalStatic()
{
    static Counter c;
    return c;
}
static int Add3(int a, int b, int c)
{
    return a + b + c;
}

extern "C" int main(int, char**);
int main(int, char**)
{
    printf("l1test: start\n");
    {
        std::vector<int> v{5, 3, 9, 1, 7};
        v.push_back(2);
        std::sort(v.begin(), v.end());
        CHECK(v.front() == 1 && v.back() == 9 && v.size() == 6);
        std::sort(v.begin(), v.end(), std::greater<int>());
        CHECK(v.front() == 9);
    }
    {
        std::map<std::string, int> m;
        m["one"] = 1;
        m["two"] = 2;
        m["three"] = 3;
        CHECK(m.size() == 3 && m.begin()->first == "one" && m["two"] == 2);
        std::list<int> l{3, 1, 2};
        l.sort();
        l.push_front(0);
        CHECK(l.front() == 0 && l.back() == 3);
        std::forward_list<int> f{1, 2, 3};
        f.reverse();
        CHECK(f.front() == 3);
        std::unordered_map<int, std::string> u;
        for (int i = 0; i < 100; ++i)
            u[i] = std::to_string(i * 7);
        CHECK(u.size() == 100 && u[13] == "91");
        std::string s = "hello";
        s += " world";
        CHECK(s.size() == 11 && s.find("wor") == 6 && s.substr(0, 5) == "hello");
    }
    {
        std::function<int(int)> fn = Square;
        CHECK(fn(7) == 49);
        int k = 10;
        std::function<int(int)> cl = [k](int x) { return x + k; };
        CHECK(cl(5) == 15);
        auto b = std::bind(Add3, 1, std::placeholders::_1, 3);
        CHECK(b(2) == 6);
        std::unique_ptr<int> up = std::make_unique<int>(4);
        std::shared_ptr<int> sp = std::make_shared<int>(8);
        CHECK(*up + *sp == 12);
    }
    {
        std::mt19937 g(42);
        std::mt19937_64 g64(42);
        CHECK(g() == 1608637542u);
        CHECK(g64() == 13930160852258120406ull);
        std::uniform_int_distribution<int> d(1, 6);
        bool inrange = true;
        for (int i = 0; i < 1000; ++i)
        {
            int r = d(g);
            inrange = inrange && r >= 1 && r <= 6;
        }
        CHECK(inrange);
        std::vector<int> v{1, 2, 3, 4, 5};
        std::shuffle(v.begin(), v.end(), g);
        std::sort(v.begin(), v.end());
        CHECK(v[0] == 1 && v[4] == 5);
    }
    {
        std::error_code ec = std::make_error_code(std::errc::no_such_file_or_directory);
        CHECK(ec.value() == 2);
        CHECK(ec.category() == std::generic_category());
        std::string msg = ec.message();
        printf("l1test: error message: %s\n", msg.c_str());
        CHECK(!msg.empty());
        std::system_error se(ec, "ctx");
        CHECK(se.code() == ec);
    }
    {
        std::atomic<int> a{0};
        std::atomic<long> big{0};
        std::mutex mu;
        int guarded = 0;
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back(
                [&]
                {
                    for (int i = 0; i < 1000; ++i)
                    {
                        a.fetch_add(1);
                        big += 2;
                        std::lock_guard<std::mutex> lk(mu);
                        ++guarded;
                    }
                });
        for (auto& th : threads)
            th.join();
        CHECK(a.load() == 4000 && big.load() == 8000 && guarded == 4000);
        std::condition_variable cv;
        bool ready = false;
        std::thread waiter(
            [&]
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return ready; });
                guarded = -1;
            });
        {
            std::lock_guard<std::mutex> lk(mu);
            ready = true;
        }
        cv.notify_all();
        waiter.join();
        CHECK(guarded == -1);
        std::promise<int> p;
        std::future<int> fut = p.get_future();
        std::thread prod([&p] { p.set_value(77); });
        CHECK(fut.get() == 77);
        prod.join();
        std::future<int> as = std::async(std::launch::async, [] { return 5; });
        CHECK(as.get() == 5);
        std::once_flag of;
        int once = 0;
        std::call_once(of, [&] { ++once; });
        std::call_once(of, [&] { ++once; });
        CHECK(once == 1);
    }
    {
        LocalStatic();
        LocalStatic();
        CHECK(Counter::constructed == 1);
        int* p = new int[1000];
        p[999] = 3;
        CHECK(p[999] == 3);
        delete[] p;
        struct alignas(64) Aligned
        {
            char c[64];
        };
        Aligned* ap = new Aligned;
        CHECK((reinterpret_cast<unsigned long>(ap) & 63) == 0);
        delete ap;
    }
    printf("l1test: %d checks passed, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
