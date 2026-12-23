#include "check.h"
#include <exception>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

struct Base
{
    virtual ~Base() = default;
};
struct Derived : Base
{
};
struct Other : Base
{
};

TEST_MAIN("exceptions_std")
{
    try { throw std::runtime_error("rt"); } catch (const std::exception &e) { CHECK(std::string(e.what()) == "rt"); }
    try { throw std::logic_error("lg"); } catch (const std::logic_error &e) { CHECK(std::string(e.what()) == "lg"); }
    try { throw std::out_of_range("oor"); } catch (const std::logic_error &) { CHECK(true); }
    try { throw std::length_error("len"); } catch (const std::logic_error &) { CHECK(true); }
    try { throw std::invalid_argument("ia"); } catch (const std::logic_error &) { CHECK(true); }
    try { throw std::domain_error("de"); } catch (const std::logic_error &) { CHECK(true); }
    try { throw std::overflow_error("of"); } catch (const std::runtime_error &) { CHECK(true); }
    try { throw std::range_error("re"); } catch (const std::runtime_error &) { CHECK(true); }
    try { throw std::underflow_error("uf"); } catch (const std::runtime_error &) { CHECK(true); }
    Base *b = new Derived;
    try { (void)dynamic_cast<Other &>(*b); CHECK(false); } catch (const std::bad_cast &) { CHECK(true); }
    delete b;
    try { std::vector<int> v(3); (void)v.at(10); CHECK(false); } catch (const std::out_of_range &) { CHECK(true); }
    try { std::string s("ab"); (void)s.at(5); CHECK(false); } catch (const std::out_of_range &) { CHECK(true); }
    try { std::vector<int> v; v.resize(v.max_size() + 1); CHECK(false); } catch (const std::length_error &) { CHECK(true); }
    try { (void)std::stoi("zz"); CHECK(false); } catch (const std::invalid_argument &) { CHECK(true); }
    try { (void)std::stoi("99999999999999"); CHECK(false); } catch (const std::out_of_range &) { CHECK(true); }
    volatile size_t huge_size = static_cast<size_t>(-1) / 2;
    try { char *huge = new char[huge_size]; delete[] huge; CHECK(false); } catch (const std::bad_alloc &) { CHECK(true); }
    std::exception_ptr carried;
    std::thread worker([&carried] {
        try { throw std::runtime_error("from thread"); } catch (...) { carried = std::current_exception(); }
    });
    worker.join();
    CHECK(carried != nullptr);
    try { std::rethrow_exception(carried); CHECK(false); } catch (const std::runtime_error &e) { CHECK(std::string(e.what()) == "from thread"); }
}
