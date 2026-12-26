#include <stdio.h>

// A program for fdb's smoke tests: a chain of calls with frame pointers, built with -g -O0 so the
// source-level commands have locals, a struct and an array to show. The smoke tests find their
// breakpoint line by the "fdb-break" marker.
namespace
{

struct FdbPoint
{
    int x;
    int y;
};

} // namespace

extern "C"
{

    [[gnu::noinline]] int fdbtarget_inner(int value)
    {
        asm volatile("" ::: "memory");
        return value * 2 + 1;
    }

    [[gnu::noinline]] int fdbtarget_middle(int value)
    {
        FdbPoint point = {value, value + 1};
        int samples[3] = {value, value * 2, value * 3};
        asm volatile("" : : "m"(point), "m"(samples) : "memory");
        const int result = fdbtarget_inner(value + 1); // fdb-break
        asm volatile("" ::: "memory");
        return result + 3;
    }

    [[gnu::noinline]] int fdbtarget_outer(int value)
    {
        const int result = fdbtarget_middle(value);
        asm volatile("" ::: "memory");
        return result + 1;
    }
}

int main()
{
    const int result = fdbtarget_outer(3);
    printf("fdbtarget: result %d\n", result);
    return result;
}
