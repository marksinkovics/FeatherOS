#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

namespace
{

void* HoldWorker(void*)
{
    for (;;)
    {
        fdbtarget_outer(5);
        usleep(20000);
    }
}

// Runs the call chain on two threads until it is killed, for the attach and thread tests.
int Hold()
{
    printf("fdbtarget: pid %d\n", static_cast<int>(getpid()));
    pthread_t worker;
    if (pthread_create(&worker, nullptr, HoldWorker, nullptr) != 0)
    {
        return 1;
    }
    printf("fdbtarget: holding\n");
    fflush(stdout);
    for (;;)
    {
        fdbtarget_outer(3);
        usleep(20000);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "hold") == 0)
    {
        return Hold();
    }
    const int result = fdbtarget_outer(3);
    printf("fdbtarget: result %d\n", result);
    return result;
}
