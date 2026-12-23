#include "check.h"
#include <exception>
#include <stdexcept>
#include <thread>

TEST_MAIN("exception_ptr")
{
    std::exception_ptr ep;
    std::thread t(
        [&]
        {
            try { throw std::runtime_error("from thread"); } catch (...) { ep = std::current_exception(); }
        });
    t.join();
    CHECK(ep != nullptr);
    try { std::rethrow_exception(ep); } catch (const std::runtime_error &e) { CHECK(std::string(e.what()) == "from thread"); }
    try
    {
        try { throw 1; } catch (...) { std::throw_with_nested(std::runtime_error("outer")); }
    }
    catch (const std::exception &e)
    {
        try { std::rethrow_if_nested(e); } catch (int i) { CHECK(i == 1); }
    }
    auto mk = std::make_exception_ptr(std::logic_error("mk"));
    try { std::rethrow_exception(mk); } catch (const std::logic_error &) { CHECK(true); }
}
