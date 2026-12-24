#ifndef FEATHEROS_LIBC_STDLIB_H
#define FEATHEROS_LIBC_STDLIB_H

#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 0x7FFFFFFF

__BEGIN_DECLS

typedef struct
{
    int quot;
    int rem;
} div_t;

typedef struct
{
    long quot;
    long rem;
} ldiv_t;

typedef struct
{
    long long quot;
    long long rem;
} lldiv_t;

__attribute__((__noreturn__)) void exit(int status);
__attribute__((__noreturn__)) void _Exit(int status);
__attribute__((__noreturn__)) void abort(void);
int atexit(void (*function)(void));

// Allocations are 16-byte aligned. Freed memory is reused, and once more than 256 KiB is free
// at the end of the heap, all but 64 KiB of it goes back to the kernel.
void* malloc(size_t size);
void* calloc(size_t count, size_t size);
void* realloc(void* pointer, size_t size);
void free(void* pointer);
// alignment is a power of two and a multiple of sizeof(void*). Returns 0, EINVAL or ENOMEM.
int posix_memalign(void** result, size_t alignment, size_t size);

// Fills buffer from the kernel's generator (getrandom). Aborts if the call fails.
void arc4random_buf(void* buffer, size_t size);
uint32_t arc4random(void);
// Uniform in [0, upper_bound) without modulo bias; 0 for a bound below 2.
uint32_t arc4random_uniform(uint32_t upper_bound);
// alignment must be a power of two (EINVAL otherwise).
void* aligned_alloc(size_t alignment, size_t size);

int abs(int value);
long labs(long value);
long long llabs(long long value);
div_t div(int numerator, int denominator);
ldiv_t ldiv(long numerator, long denominator);
lldiv_t lldiv(long long numerator, long long denominator);

// Correctly rounded; hexadecimal ("0x1.8p3"), "inf", "infinity" and "nan" are accepted.
double strtod(const char* text, char** end);
float strtof(const char* text, char** end);
long double strtold(const char* text, char** end);
double atof(const char* text);
int atoi(const char* text);
long atol(const char* text);
long long atoll(const char* text);
long strtol(const char* text, char** end, int base);
long long strtoll(const char* text, char** end, int base);
unsigned long strtoul(const char* text, char** end, int base);
unsigned long long strtoull(const char* text, char** end, int base);

void qsort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*));
void* bsearch(const void* key, const void* base, size_t count, size_t size,
              int (*compare)(const void*, const void*));

// The absolute path of an existing file, with every symbolic link, ".", ".." and repeated '/'
// resolved, in resolved (PATH_MAX bytes) or, when that is null, in a buffer from malloc.
// Runs command through sh -c and returns the wait status; null asks whether a shell exists.
int system(const char* command);
char* realpath(const char* path, char* resolved);

// Replace the six trailing 'X' of path with letters and digits so that the name is new, then
// create it: mkstemp a regular file (O_RDWR | O_CREAT | O_EXCL, mode 0600) and return its
// descriptor, mkdtemp a directory (mode 0700) and return path. A path that does not end in
// "XXXXXX" is EINVAL; any other failure leaves path as it was given. Up to 100 names are tried
// before EEXIST.
int mkstemp(char* path);
char* mkdtemp(char* path);

char* getenv(const char* name);
int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);

int rand(void);
void srand(unsigned int seed);

// Pseudo-terminals. posix_openpt takes O_RDWR, optionally with O_NOCTTY and O_CLOEXEC, and opens
// "/dev/ptmx". There are no owners or permissions, so grantpt only checks that the descriptor is a
// master. ptsname returns a static buffer that the next call overwrites.
int posix_openpt(int flags);
int grantpt(int descriptor);
int unlockpt(int descriptor);
char* ptsname(int descriptor);
int ptsname_r(int descriptor, char* buffer, size_t capacity);

__END_DECLS

#endif
