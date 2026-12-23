#pragma once
#include <stdio.h>

static int g_failed = 0;

#define CHECK(cond)                                                      \
    do                                                                   \
    {                                                                    \
        if (!(cond))                                                     \
        {                                                                \
            printf("  check failed line %d: %s\n", __LINE__, #cond);    \
            g_failed++;                                                  \
        }                                                                \
    } while (0)

#define TEST_MAIN(name)                                                  \
    static void RunTests();                                              \
    int main()                                                           \
    {                                                                    \
        RunTests();                                                      \
        printf("%s: %s\n", name, g_failed ? "FAIL" : "ok");              \
        return g_failed ? 1 : 0;                                         \
    }                                                                    \
    static void RunTests()
