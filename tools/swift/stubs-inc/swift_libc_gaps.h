#pragma once
// Declarations the Swift compiler's C++ needs that our libc lacks (docs/plans/l4-libc-gaps.md).
// Only for the compile check; each line goes when src/libc declares the same.
#include <stddef.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef long clock_t;
typedef unsigned int wint_t;
#ifndef CLOCKS_PER_SEC
#define CLOCKS_PER_SEC 1000000L
#endif
clock_t clock(void);
long double atan2l(long double, long double);
int iswalnum(wint_t);
int iswdigit(wint_t);
int iswspace(wint_t);
size_t wcslen(const wchar_t*);
long wcstol(const wchar_t*, wchar_t**, int);
#ifdef __cplusplus
}
namespace std {
using ::clock_t;
using ::clock;
using ::iswalnum;
using ::iswdigit;
using ::iswspace;
using ::wcslen;
using ::wcstol;
}
#endif
