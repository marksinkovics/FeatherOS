#ifndef FEATHEROS_CMAKE_WCHAR_H
#define FEATHEROS_CMAKE_WCHAR_H
// The least of <wchar.h> that CMake's bundled libraries compile against; compat.c has the
// functions, with UTF-8 as the only multibyte encoding.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef unsigned int wint_t;
typedef struct
{
    unsigned int state;
    unsigned int value;
} mbstate_t;

#define WEOF ((wint_t)-1)

#ifdef __cplusplus
extern "C" {
#endif
size_t wcslen(const wchar_t* text);
int wcscmp(const wchar_t* a, const wchar_t* b);
int wcsncmp(const wchar_t* a, const wchar_t* b, size_t count);
wchar_t* wcscpy(wchar_t* to, const wchar_t* from);
wchar_t* wcschr(const wchar_t* text, wchar_t c);
wchar_t* wmemchr(const wchar_t* text, wchar_t c, size_t count);
int wmemcmp(const wchar_t* a, const wchar_t* b, size_t count);
wchar_t* wmemcpy(wchar_t* to, const wchar_t* from, size_t count);
wchar_t* wmemmove(wchar_t* to, const wchar_t* from, size_t count);
wchar_t* wmemset(wchar_t* to, wchar_t c, size_t count);
size_t mbrtowc(wchar_t* out, const char* text, size_t count, mbstate_t* state);
size_t wcrtomb(char* out, wchar_t c, mbstate_t* state);
size_t mbrlen(const char* text, size_t count, mbstate_t* state);
int mbsinit(const mbstate_t* state);
size_t mbstowcs(wchar_t* to, const char* from, size_t count);
size_t wcstombs(char* to, const wchar_t* from, size_t count);
int wcwidth(wchar_t c);
#ifdef __cplusplus
}
#endif
#endif
