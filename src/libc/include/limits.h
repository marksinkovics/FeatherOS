#ifndef FEATHEROS_LIBC_LIMITS_H
#define FEATHEROS_LIBC_LIMITS_H

// GCC's own limits.h has the basic limits; in C++ it leaves the long long ones to the C library.
#include_next <limits.h>

#ifndef LLONG_MAX
#define LLONG_MAX __LONG_LONG_MAX__
#endif
#ifndef LLONG_MIN
#define LLONG_MIN (-LLONG_MAX - 1LL)
#endif
#ifndef ULLONG_MAX
#define ULLONG_MAX (LLONG_MAX * 2ULL + 1ULL)
#endif

// The kernel's limits, as POSIX names them. PATH_MAX counts the terminator; NAME_MAX does not.
#define PIPE_BUF 512
#define PATH_MAX 1024
// The longest command line posix_spawn passes, with its terminator; at most 128 words.
#define ARG_MAX 16384
#define _POSIX_ARG_MAX 4096
#define HOST_NAME_MAX 64
#define NAME_MAX 255

// The C library's limits for pthread_key_create.
#define PTHREAD_KEYS_MAX 128
#define PTHREAD_DESTRUCTOR_ITERATIONS 4

#endif
