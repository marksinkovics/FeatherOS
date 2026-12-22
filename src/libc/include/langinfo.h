#ifndef FEATHEROS_LIBC_LANGINFO_H
#define FEATHEROS_LIBC_LANGINFO_H

#include <sys/cdefs.h>

// The "C" locale's strings. CODESET is "UTF-8" because multibyte text is always UTF-8.
typedef int nl_item;

#define CODESET 0
#define RADIXCHAR 1
#define THOUSEP 2
#define YESEXPR 3
#define NOEXPR 4
#define D_T_FMT 5
#define D_FMT 6
#define T_FMT 7
#define T_FMT_AMPM 8
#define AM_STR 9
#define PM_STR 10
#define DAY_1 16
#define DAY_2 17
#define DAY_3 18
#define DAY_4 19
#define DAY_5 20
#define DAY_6 21
#define DAY_7 22
#define ABDAY_1 24
#define ABDAY_2 25
#define ABDAY_3 26
#define ABDAY_4 27
#define ABDAY_5 28
#define ABDAY_6 29
#define ABDAY_7 30
#define MON_1 32
#define MON_2 33
#define MON_3 34
#define MON_4 35
#define MON_5 36
#define MON_6 37
#define MON_7 38
#define MON_8 39
#define MON_9 40
#define MON_10 41
#define MON_11 42
#define MON_12 43
#define ABMON_1 48
#define ABMON_2 49
#define ABMON_3 50
#define ABMON_4 51
#define ABMON_5 52
#define ABMON_6 53
#define ABMON_7 54
#define ABMON_8 55
#define ABMON_9 56
#define ABMON_10 57
#define ABMON_11 58
#define ABMON_12 59

__BEGIN_DECLS

char* nl_langinfo(nl_item item);

__END_DECLS

#endif
