#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <exception>
#include <new>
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

int CompareThrowing(const void* left, const void* right)
{
    const int a = *static_cast<const int*>(left);
    const int b = *static_cast<const int*>(right);
    if (a == 3 || b == 3)
    {
        throw AppError("compare", 3);
    }
    return a - b;
}

void* ThreadCatches(void*)
{
    try
    {
        throw 5;
    }
    catch (int value)
    {
        return reinterpret_cast<void*>(static_cast<long>(value));
    }
}

void* ThreadThrows(void*)
{
    throw std::runtime_error("thread boom");
}

int handler_calls = 0;

void CountingHandler()
{
    ++handler_calls;
    std::set_new_handler(nullptr);
}

[[gnu::noinline]] void ThrowNested()
{
    try
    {
        throw std::runtime_error("inner");
    }
    catch (...)
    {
        std::throw_with_nested(std::logic_error("outer"));
    }
}

void NestedChecks()
{
    try
    {
        ThrowNested();
    }
    catch (const std::logic_error& error)
    {
        Check(strcmp(error.what(), "outer") == 0, "nested outer what");
        try
        {
            std::rethrow_if_nested(error);
            Check(false, "nested not rethrown");
        }
        catch (const std::runtime_error& inner)
        {
            Check(strcmp(inner.what(), "inner") == 0, "nested inner what");
        }
    }
    try
    {
        std::rethrow_if_nested(std::runtime_error("plain"));
        Check(true, "plain exception has no nested one");
    }
    catch (...)
    {
        Check(false, "plain exception rethrown");
    }
    try
    {
        std::throw_with_nested(7);
    }
    catch (int value)
    {
        Check(value == 7, "throw_with_nested of a non-class");
    }
}

void AllocationChecks()
{
    volatile size_t huge = ~static_cast<size_t>(0) / 2;
    char* volatile block = nullptr;
    try
    {
        block = new char[huge];
        Check(false, "huge new returned");
    }
    catch (const std::bad_alloc& error)
    {
        Check(strcmp(error.what(), "std::bad_alloc") == 0, "bad_alloc from new");
    }
    Check(new (std::nothrow) char[huge] == nullptr, "nothrow new returns null");
    std::set_new_handler(CountingHandler);
    try
    {
        block = new char[huge];
        Check(false, "huge new returned after handler");
    }
    catch (const std::bad_alloc&)
    {
        Check(handler_calls == 1, "new_handler called once before bad_alloc");
    }
    Check(std::get_new_handler() == nullptr, "new_handler cleared");
}

void CallbackChecks()
{
    int values[] = {5, 1, 3, 2};
    try
    {
        qsort(values, 4, sizeof(int), CompareThrowing);
        Check(false, "qsort comparator did not throw");
    }
    catch (const AppError& error)
    {
        Check(error.code == 3, "exception through qsort");
    }
    int key = 3;
    try
    {
        (void)bsearch(&key, values, 4, sizeof(int), CompareThrowing);
        Check(false, "bsearch comparator did not throw");
    }
    catch (const AppError& error)
    {
        Check(error.code == 3, "exception through bsearch");
    }
    pthread_t thread{};
    void* result = nullptr;
    pthread_create(&thread, nullptr, ThreadCatches, nullptr);
    pthread_join(thread, &result);
    Check(reinterpret_cast<long>(result) == 5, "exception caught inside a thread");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "uncaught") == 0)
    {
        throw AppError("uncaught test", 1);
    }
    if (argc > 1 && strcmp(argv[1], "uncaught-thread") == 0)
    {
        pthread_t thread{};
        pthread_create(&thread, nullptr, ThreadThrows, nullptr);
        pthread_join(thread, nullptr);
        return 0;
    }
    NestedChecks();
    AllocationChecks();
    CallbackChecks();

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
    try
    {
        Deep(3);
    }
    catch (const AppError&)
    {
    }
    clock_gettime(CLOCK_MONOTONIC, &stop);
    printf("eh-test: first throw took %lld us\n",
           (stop.tv_sec - start.tv_sec) * 1000000LL + (stop.tv_nsec - start.tv_nsec) / 1000);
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
