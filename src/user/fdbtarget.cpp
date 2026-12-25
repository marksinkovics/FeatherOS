#include <stdio.h>

// A program for fdb's smoke test: a chain of calls with frame pointers.
extern "C"
{

    [[gnu::noinline]] int fdbtarget_inner(int value)
    {
        asm volatile("" ::: "memory");
        return value * 2 + 1;
    }

    [[gnu::noinline]] int fdbtarget_middle(int value)
    {
        const int result = fdbtarget_inner(value + 1);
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
