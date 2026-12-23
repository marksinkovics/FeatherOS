#include <stdio.h>
#include <time.h>

#include <exception>
#include <stdexcept>
#include <string>
#include <typeinfo>

namespace
{

int failures = 0;
int checks = 0;
int live = 0;

void Check(bool condition, const char* what)
{
    ++checks;
    if (!condition)
    {
        ++failures;
        printf("eh-test FAIL: %s\n", what);
    }
}

struct Guard
{
    Guard()
    {
        ++live;
    }
    ~Guard()
    {
        --live;
    }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

struct Shape
{
    virtual ~Shape() = default;
    virtual int Sides() const
    {
        return 0;
    }
};

struct Square : Shape
{
    int Sides() const override
    {
        return 4;
    }
};

struct Circle : Shape
{
};

struct AppError : std::runtime_error
{
    AppError(const char* what, int code) : std::runtime_error(what), code(code) {}
    int code;
};

[[gnu::noinline]] void Deep(int depth)
{
    Guard guard;
    if (depth == 0)
    {
        throw AppError("deep", 7);
    }
    Deep(depth - 1);
}

[[gnu::noinline]] void ThrowInt(int value)
{
    throw value;
}

} // namespace

int main()
{
    try
    {
        ThrowInt(42);
        Check(false, "int not thrown");
    }
    catch (int value)
    {
        Check(value == 42, "int value");
    }

    try
    {
        throw std::runtime_error("boom");
    }
    catch (const std::exception& error)
    {
        Check(std::string(error.what()) == "boom", "runtime_error what via exception&");
    }

    try
    {
        throw std::out_of_range(std::string("range"));
    }
    catch (const std::logic_error& error)
    {
        Check(std::string(error.what()) == "range", "out_of_range as logic_error");
    }

    try
    {
        Deep(5);
    }
    catch (const AppError& error)
    {
        Check(error.code == 7 && std::string(error.what()) == "deep", "derived class");
        Check(live == 0, "destructors ran while unwinding");
    }

    try
    {
        try
        {
            throw std::invalid_argument("inner");
        }
        catch (const std::invalid_argument&)
        {
            throw;
        }
    }
    catch (const std::exception& error)
    {
        Check(std::string(error.what()) == "inner", "rethrow");
    }

    try
    {
        throw 3.5;
    }
    catch (int)
    {
        Check(false, "double caught as int");
    }
    catch (...)
    {
        Check(true, "catch all");
    }

    Square square;
    Circle circle;
    Shape* shapes[] = {&square, &circle};
    Check(dynamic_cast<Square*>(shapes[0]) != nullptr, "dynamic_cast down ok");
    Check(dynamic_cast<Square*>(shapes[1]) == nullptr, "dynamic_cast down fails");
    try
    {
        (void)dynamic_cast<Square&>(*shapes[1]);
        Check(false, "bad_cast not thrown");
    }
    catch (const std::bad_cast&)
    {
        Check(true, "bad_cast");
    }

    Check(typeid(square) == typeid(Square), "typeid static");
    Check(typeid(*shapes[1]) == typeid(Circle), "typeid dynamic");
    Check(typeid(square) != typeid(circle), "typeid differs");
    Check(typeid(int) == typeid(int) && typeid(int) != typeid(long), "typeid builtin");

    std::exception_ptr pointer;
    try
    {
        throw std::length_error("saved");
    }
    catch (...)
    {
        pointer = std::current_exception();
    }
    try
    {
        std::rethrow_exception(pointer);
    }
    catch (const std::length_error& error)
    {
        Check(std::string(error.what()) == "saved", "exception_ptr");
    }
    Check(std::uncaught_exceptions() == 0, "no uncaught exception");

    try
    {
        std::rethrow_exception(std::make_exception_ptr(std::string("text")));
    }
    catch (const std::string& text)
    {
        Check(text == "text", "make_exception_ptr");
    }

    timespec start{};
    timespec stop{};
    clock_gettime(CLOCK_MONOTONIC, &start);
    constexpr int Throws = 200;
    for (int round = 0; round < Throws; ++round)
    {
        try
        {
            Deep(3);
        }
        catch (const AppError&)
        {
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &stop);
    const long long micros = (stop.tv_sec - start.tv_sec) * 1000000LL +
                             (stop.tv_nsec - start.tv_nsec) / 1000;
    printf("eh-test: %d throws through 4 frames took %lld us\n", Throws, micros);

    printf("eh-test: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
