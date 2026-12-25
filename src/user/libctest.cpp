#include "syscall.h"

#include <arpa/inet.h>
#undef NDEBUG // the CheckAssert child needs a live assert in Release builds too
#include <assert.h>
#include <ctype.h>
#include <dlfcn.h>
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <featheros.h>
#include <featheros/security.h>
#include <fcntl.h>
#include <grp.h>
#include <inttypes.h>
#include <langinfo.h>
#include <libgen.h>
#include <locale.h>
#include <limits.h>
#include <malloc.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <sched.h>
#include <sched.h>
#include <setjmp.h>
#include <sys/select.h>
#include <sys/param.h>
#include <regex.h>
#include <utime.h>
#include <syslog.h>
#include <paths.h>
#include <signal.h>
#include <stdarg.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sysexits.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <uchar.h>
#include <unistd.h>
#include <utime.h>

// The tests call these functions the ways the checks warn about, to see how they behave.
// NOLINTBEGIN(bugprone-unchecked-string-to-number-conversion)
// NOLINTBEGIN(bugprone-unsafe-functions)
// NOLINTBEGIN(bugprone-random-generator-seed)
// NOLINTBEGIN(bugprone-suspicious-memory-comparison)
// NOLINTBEGIN(clang-analyzer-unix.cstring.NullArg)
// NOLINTBEGIN(clang-analyzer-unix.StdCLibraryFunctions)
// NOLINTBEGIN(clang-analyzer-unix.Stream)

namespace
{

static_assert(NCCS > VEOL && NCCS > VQUIT && NCCS > VKILL && NCCS > VSTART && NCCS > VSTOP);
static_assert(ECHOE == 0x20 && ECHOK == 0x40 && NOFLSH == 0x80 && TOSTOP == 0x200);
static_assert(IGNPAR == 0x200 && IXANY == 0x400 && IXOFF == 0x800 && ONLCR == 2 && PARODD == 8);
static_assert(IPTOS_LOWDELAY == 0x10 && IPTOS_THROUGHPUT == 0x08);

constexpr char Help[] =
    "usage: libctest one \"two words\"\n"
    "Checks the C library: startup and arguments, constructors, string.h, ctype.h,\n"
    "stdlib.h, errno, setjmp, exit handlers, the console descriptors, stat, process\n"
    "IDs, the environment, the heap, stdio, files and directories, /dev, /tmp,\n"
    "/proc, getnameinfo, time, posix_spawn with file actions, dup, fcntl, pipes,\n"
    "non-blocking pipes and loopback sockets, the FeatherOS extensions, threads and\n"
    "their keys, uchar.h, inttypes.h, and floating point. It asks for three lines\n"
    "of input at \"> \" prompts.";

#if defined(__x86_64__)
constexpr uintptr_t KernelAddress = 0xFFFF800000000000;
#elif defined(__aarch64__)
constexpr uintptr_t KernelAddress = 0xFFFF000000000000;
#endif

uint64_t passed_checks = 0;
bool constructor_ran = false;
bool second_handler_ran = false;
bool handlers_in_order = false;
bool static_object_destroyed = false;

void Check(bool passed, const char* name)
{
    if (!passed)
    {
        printf("libctest: failed %s\n", name);
        exit(1);
    }
    ++passed_checks;
}

struct StaticObject
{
    StaticObject() : constructed(true) {}
    ~StaticObject()
    {
        static_object_destroyed = handlers_in_order;
    }
    bool constructed;
};

StaticObject static_object;

__attribute__((constructor)) void MarkConstructorRan()
{
    constructor_ran = true;
}

// Runs from .fini_array, after every atexit handler and static destructor.
__attribute__((destructor)) void ReportExitOrder()
{
    if (static_object_destroyed)
    {
        // Buffered, so this also checks that exit flushes stdout after the destructors.
        printf("libctest: exit handlers ran in order\n");
    }
}

void FirstHandler()
{
    handlers_in_order = second_handler_ran;
}

void SecondHandler()
{
    second_handler_ran = true;
}

int CountCalls()
{
    static int calls = 0;
    return ++calls;
}

int LocalStatic()
{
    static const int value = CountCalls();
    return value;
}

void CheckArguments(int argc, char** argv)
{
    Check(argc == 3, "argc");
    // A program found in /bin gets its path, one from /system its bare name.
    Check(strcmp(argv[0], "libctest") == 0 || strcmp(argv[0], "/bin/libctest") == 0, "argv[0]");
    Check(strcmp(argv[1], "one") == 0, "argv[1]");
    Check(strcmp(argv[2], "two words") == 0, "quoted argv[2]");
    Check(argv[argc] == nullptr, "argv terminator");
    Check(featheros_argument_count() == argc && featheros_argument_values() == argv,
          "featheros_argument_count and featheros_argument_values");
    // The strings are writable copies, so strtok may split them in place.
    Check(strcmp(strtok(argv[2], " "), "two") == 0, "strtok on argv");
}

void CheckStartup()
{
    Check(static_object.constructed, "static constructor");
    Check(constructor_ran, "constructor attribute");
    Check(LocalStatic() == 1 && LocalStatic() == 1, "function-local static");
    Check(atexit(FirstHandler) == 0 && atexit(SecondHandler) == 0, "atexit");
}

void CheckMemory()
{
    char buffer[16];
    Check(memset(buffer, 'x', 4) == buffer && buffer[3] == 'x', "memset");
    Check(memcpy(buffer, "abcdef", 7) == buffer && strcmp(buffer, "abcdef") == 0, "memcpy");
    memmove(buffer + 2, buffer, 4);
    Check(strcmp(buffer, "ababcd") == 0, "memmove forward overlap");
    memmove(buffer, buffer + 2, 5);
    Check(strcmp(buffer, "abcd") == 0, "memmove backward overlap");
    Check(memcmp("abc", "abd", 3) < 0 && memcmp("abd", "abc", 3) > 0, "memcmp order");
    Check(memcmp("abc", "abd", 2) == 0, "memcmp prefix");
    Check(memcmp("\xff", "\x01", 1) > 0, "memcmp unsigned bytes");
    const char bytes[] = {'h', 'e', 'l', 'l', 'o'};
    Check(memchr(bytes, 'l', sizeof(bytes)) == bytes + 2 &&
              memchr(bytes, 'z', sizeof(bytes)) == nullptr,
          "memchr");
}

// Not loops the compiler may turn into calls to memcpy or memmove.
void ReferenceCopy(volatile unsigned char* to, const volatile unsigned char* from, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        to[index] = from[index];
    }
}

constexpr size_t CopyGuard = 16;
constexpr size_t CopyLongest = 4096 + 3;
constexpr unsigned char CopyGuardByte = 0xA5;
alignas(16) unsigned char copy_source[CopyLongest + 32];
alignas(16) unsigned char copy_target[CopyGuard + 16 + CopyLongest + CopyGuard + 16];
alignas(16) unsigned char copy_expected[sizeof(copy_target)];
alignas(16) unsigned char copy_saved[CopyLongest];

bool CopiesExactly(size_t destination, size_t source, size_t count)
{
    const size_t size = CopyGuard + destination + count + CopyGuard;
    for (size_t index = 0; index < size; ++index)
    {
        copy_target[index] = CopyGuardByte;
        copy_expected[index] = CopyGuardByte;
    }
    ReferenceCopy(copy_expected + CopyGuard + destination, copy_source + source, count);
    const void* returned =
        memcpy(copy_target + CopyGuard + destination, copy_source + source, count);
    if (returned != copy_target + CopyGuard + destination)
    {
        return false;
    }
    for (size_t index = 0; index < size; ++index)
    {
        if (copy_target[index] != copy_expected[index])
        {
            return false;
        }
    }
    return true;
}

// Both ranges in one buffer, so the pairs overlap forwards, backwards and not at all.
bool MovesExactly(size_t destination, size_t source, size_t count)
{
    const size_t size = CopyGuard + 16 + count + CopyGuard;
    for (size_t index = 0; index < size; ++index)
    {
        copy_target[index] = static_cast<unsigned char>(index * 5 + 1);
        copy_expected[index] = copy_target[index];
    }
    ReferenceCopy(copy_saved, copy_target + CopyGuard + source, count);
    ReferenceCopy(copy_expected + CopyGuard + destination, copy_saved, count);
    const void* returned =
        memmove(copy_target + CopyGuard + destination, copy_target + CopyGuard + source, count);
    if (returned != copy_target + CopyGuard + destination)
    {
        return false;
    }
    for (size_t index = 0; index < size; ++index)
    {
        if (copy_target[index] != copy_expected[index])
        {
            return false;
        }
    }
    return true;
}

// Every pair of offsets into a word and every short length, then a long one that ends 3 bytes past
// a word; memcpy goes by words where it can, so the guard bytes either side must stay.
void CheckMemoryCopy()
{
    for (size_t index = 0; index < sizeof(copy_source); ++index)
    {
        copy_source[index] = static_cast<unsigned char>(index * 7 + 3);
    }
    for (size_t destination = 0; destination < 16; ++destination)
    {
        bool exact = true;
        for (size_t source = 0; source < 16; ++source)
        {
            for (size_t count = 0; count <= 80; ++count)
            {
                exact = CopiesExactly(destination, source, count) && exact;
            }
        }
        Check(exact, "memcpy at every offset pair and length up to 80");
    }
    bool exact = true;
    for (size_t destination = 0; destination < 16; ++destination)
    {
        for (size_t source = 0; source < 16; ++source)
        {
            exact = CopiesExactly(destination, source, CopyLongest) && exact;
        }
    }
    Check(exact, "memcpy of 4099 bytes at every offset pair");
    exact = true;
    for (size_t destination = 0; destination < 16; ++destination)
    {
        for (size_t source = 0; source < 16; ++source)
        {
            for (size_t count = 0; count <= 80; ++count)
            {
                exact = MovesExactly(destination, source, count) && exact;
            }
            exact = MovesExactly(destination, source, CopyLongest) && exact;
        }
    }
    Check(exact, "memmove at every offset pair, overlapping or not");
}

void CheckStrings()
{
    char buffer[16];
    Check(strlen("") == 0 && strlen("feather") == 7, "strlen");
    Check(strnlen("feather", 3) == 3 && strnlen("os", 8) == 2, "strnlen");
    Check(strcpy(buffer, "os") == buffer && strcmp(buffer, "os") == 0, "strcpy");
    memset(buffer, 'x', sizeof(buffer));
    strncpy(buffer, "ab", 5);
    Check(buffer[1] == 'b' && buffer[2] == '\0' && buffer[4] == '\0' && buffer[5] == 'x',
          "strncpy pads");
    strcpy(buffer, "feather");
    Check(strcmp(strcat(buffer, "os"), "featheros") == 0, "strcat");
    strcpy(buffer, "ab");
    Check(strcmp(strncat(buffer, "cdef", 2), "abcd") == 0, "strncat");
    Check(strcmp("a", "b") < 0 && strcmp("b", "a") > 0 && strcmp("a", "a") == 0, "strcmp");
    Check(strcmp("ab", "abc") < 0, "strcmp prefix");
    Check(strncmp("abcx", "abcy", 3) == 0 && strncmp("abcx", "abcy", 4) < 0, "strncmp");

    const char path[] = "/home/docs/plan.txt";
    Check(strchr(path, 'o') == path + 2 && strchr(path, 'z') == nullptr, "strchr");
    Check(strchr(path, '\0') == path + strlen(path), "strchr terminator");
    Check(strrchr(path, '/') == path + 10, "strrchr");
    Check(strstr(path, "docs") == path + 6 && strstr(path, "nope") == nullptr, "strstr");
    Check(strstr(path, "") == path, "strstr empty pattern");
    Check(strspn("  \tword", " \t") == 3 && strcspn("key=value", "=") == 3, "strspn/strcspn");
    Check(strpbrk(path, ".") == path + 15 && strpbrk(path, "!?") == nullptr, "strpbrk");

    char line[] = " ls  -l /home ";
    Check(strcmp(strtok(line, " "), "ls") == 0, "strtok first");
    Check(strcmp(strtok(nullptr, " "), "-l") == 0, "strtok second");
    Check(strcmp(strtok(nullptr, " "), "/home") == 0, "strtok last");
    Check(strtok(nullptr, " ") == nullptr, "strtok end");
    char pairs[] = "a=1;b=2";
    char* state = nullptr;
    Check(strcmp(strtok_r(pairs, ";", &state), "a=1") == 0 &&
              strcmp(strtok_r(nullptr, ";", &state), "b=2") == 0 &&
              strtok_r(nullptr, ";", &state) == nullptr,
          "strtok_r");
    Check(strcmp(strerror(ENOENT), "No such file or directory") == 0, "strerror");
    Check(strcmp(strerror(9999), "Unknown error") == 0, "strerror unknown");
}

void CheckCharacterClasses()
{
    Check(isalpha('a') && isalpha('Z') && !isalpha('1') && !isalpha(-1), "isalpha");
    Check(isdigit('7') && !isdigit('a'), "isdigit");
    Check(isxdigit('F') && isxdigit('a') && !isxdigit('g'), "isxdigit");
    Check(isalnum('q') && isalnum('3') && !isalnum('_'), "isalnum");
    Check(isspace(' ') && isspace('\t') && isspace('\n') && !isspace('x'), "isspace");
    Check(isblank('\t') && !isblank('\n'), "isblank");
    Check(isupper('Q') && !isupper('q') && islower('q') && !islower('Q'), "isupper/islower");
    Check(ispunct('!') && !ispunct('a') && !ispunct(' '), "ispunct");
    Check(isprint(' ') && !isprint('\n') && isgraph('~') && !isgraph(' '), "isprint/isgraph");
    Check(iscntrl('\n') && iscntrl(0x7F) && !iscntrl('a'), "iscntrl");
    Check(tolower('A') == 'a' && toupper('z') == 'Z' && toupper('1') == '1', "case mapping");
}

void CheckIntegerParsing()
{
    char* end = nullptr;
    const char signed_text[] = "  -42xyz";
    Check(strtol(signed_text, &end, 10) == -42 && end == signed_text + 5, "strtol sign and end");
    Check(strtol("0x1F", nullptr, 0) == 31 && strtol("017", nullptr, 0) == 15 &&
              strtol("19", nullptr, 0) == 19,
          "strtol base 0");
    Check(strtol("z", nullptr, 36) == 35 && strtol("-101", nullptr, 2) == -5, "strtol bases");
    const char bare_prefix[] = "0x";
    Check(strtol(bare_prefix, &end, 16) == 0 && end == bare_prefix + 1, "strtol bare 0x");
    const char no_digits[] = "abc";
    Check(strtol(no_digits, &end, 10) == 0 && end == no_digits, "strtol no digits");
    errno = 0;
    Check(strtol("9223372036854775808", nullptr, 10) == LONG_MAX && errno == ERANGE,
          "strtol overflow");
    errno = 0;
    Check(strtol("-9223372036854775808", nullptr, 10) == LONG_MIN && errno == 0, "strtol minimum");
    errno = 0;
    Check(strtol("1", nullptr, 1) == 0 && errno == EINVAL, "strtol invalid base");
    Check(strtoul("-1", nullptr, 10) == ULONG_MAX, "strtoul negation");
    errno = 0;
    Check(strtoul("18446744073709551616", nullptr, 10) == ULONG_MAX && errno == ERANGE,
          "strtoul overflow");
    Check(strtoull("ffffffffffffffff", nullptr, 16) == ULLONG_MAX, "strtoull hex");
    Check(strtoll("-77", nullptr, 8) == -63, "strtoll octal");
    Check(atoi("123") == 123 && atoi(" -7") == -7 && atol("40") == 40 && atoll("-5") == -5,
          "atoi family");

    char formatted[64];
    snprintf(formatted, sizeof(formatted), "%" PRId64 " %" PRIx32 " %" PRIuMAX " %" PRIdFAST8,
             INT64_MIN, UINT32_C(0xBEEF), UINTMAX_MAX, static_cast<int_fast8_t>(-5));
    Check(strcmp(formatted, "-9223372036854775808 beef 18446744073709551615 -5") == 0,
          "inttypes.h printf formats");
    int16_t small = 0;
    int_fast8_t fast = 0;
    uint64_t wide = 0;
    Check(sscanf("-300 7 ffffffffffffffff", "%" SCNd16 " %" SCNdFAST8 " %" SCNx64, &small, &fast,
                 &wide) == 3 &&
              small == -300 && fast == 7 && wide == UINT64_MAX,
          "inttypes.h scanf formats");
    Check(strtoimax("-0x10", &end, 0) == -16 && *end == '\0' &&
              strtoumax("777", nullptr, 8) == 511 && imaxabs(-9) == 9 &&
              imaxdiv(-7, 2).quot == -3 && imaxdiv(-7, 2).rem == -1,
          "strtoimax, strtoumax, imaxabs and imaxdiv");
}

void CheckUnicodeConversion()
{
    mbstate_t state = {};
    char32_t character = 0;
    const char euro[] = "\xE2\x82\xAC";
    Check(mbrtoc32(&character, euro, 2, &state) == static_cast<size_t>(-2) &&
              mbrtoc32(&character, euro + 2, 1, &state) == 1 && character == 0x20AC,
          "mbrtoc32 across calls");
    char bytes[4];
    Check(c32rtomb(bytes, 0x1F600, &state) == 4 && memcmp(bytes, "\xF0\x9F\x98\x80", 4) == 0,
          "c32rtomb");
    errno = 0;
    Check(c32rtomb(bytes, 0xD800, &state) == static_cast<size_t>(-1) && errno == EILSEQ,
          "c32rtomb refuses a surrogate");
    state = {};
    char16_t units[2] = {};
    Check(mbrtoc16(&units[0], "\xF0\x9F\x98\x80", 4, &state) == 4 &&
              mbrtoc16(&units[1], "", 1, &state) == static_cast<size_t>(-3) && units[0] == 0xD83D &&
              units[1] == 0xDE00,
          "mbrtoc16 returns a surrogate pair");
    Check(c16rtomb(bytes, units[0], &state) == 0 && c16rtomb(bytes, units[1], &state) == 4 &&
              memcmp(bytes, "\xF0\x9F\x98\x80", 4) == 0,
          "c16rtomb joins a surrogate pair");
}

void CheckArithmetic()
{
    Check(abs(-5) == 5 && labs(-6L) == 6 && llabs(-7LL) == 7 && abs(3) == 3, "abs family");
    const div_t quotient = div(7, -2);
    Check(quotient.quot == -3 && quotient.rem == 1, "div truncates");
    const ldiv_t long_quotient = ldiv(-9L, 4L);
    Check(long_quotient.quot == -2 && long_quotient.rem == -1, "ldiv");
    srand(5);
    const int first = rand();
    srand(5);
    Check(rand() == first && first >= 0 && first <= RAND_MAX, "srand repeats rand");
}

int CompareInts(const void* left, const void* right)
{
    const int a = *static_cast<const int*>(left);
    const int b = *static_cast<const int*>(right);
    return (a > b) - (a < b);
}

struct Entry
{
    char key;
    int value;
};

int CompareEntries(const void* left, const void* right)
{
    return static_cast<const Entry*>(left)->key - static_cast<const Entry*>(right)->key;
}

void CheckSorting()
{
    int numbers[] = {5, 3, 9, 1, 3, 0, -2, 8, 7};
    const int sorted[] = {-2, 0, 1, 3, 3, 5, 7, 8, 9};
    qsort(numbers, 9, sizeof(int), CompareInts);
    Check(memcmp(numbers, sorted, sizeof(sorted)) == 0, "qsort ints");
    Entry entries[] = {{'d', 4}, {'a', 1}, {'c', 3}, {'b', 2}};
    qsort(entries, 4, sizeof(Entry), CompareEntries);
    Check(entries[0].value == 1 && entries[3].value == 4, "qsort structs");
    const int present = 7;
    const int missing = 4;
    Check(bsearch(&present, numbers, 9, sizeof(int), CompareInts) == &numbers[6], "bsearch found");
    Check(bsearch(&missing, numbers, 9, sizeof(int), CompareInts) == nullptr, "bsearch missing");
    qsort(numbers, 0, sizeof(int), CompareInts);
}

jmp_buf jump_target;

void JumpFromInner()
{
    longjmp(jump_target, 7);
}

void JumpFromOuter()
{
    char frame[64];
    memset(frame, 0, sizeof(frame));
    JumpFromInner();
}

#if defined(__aarch64__)
// d8 is written behind the compiler's back: declaring it clobbered would make the compiler save
// and restore it around the asm, hiding a longjmp that does not.
void SetD8(uint64_t bits)
{
    asm volatile("fmov d8, %0" : : "r"(bits));
}

uint64_t GetD8()
{
    uint64_t bits;
    asm volatile("fmov %0, d8" : "=r"(bits));
    return bits;
}

[[noreturn]] void JumpWithD8Changed()
{
    SetD8(0x2222);
    longjmp(jump_target, 1);
}
#endif

// AArch64 callers expect d8-d15 to survive calls; x86-64 has no callee-saved vector registers.
bool LongjmpRestoresVectorRegisters()
{
#if defined(__aarch64__)
    const uint64_t original = GetD8();
    SetD8(0x1111);
    if (setjmp(jump_target) == 0)
    {
        JumpWithD8Changed();
    }
    const bool restored = GetD8() == 0x1111;
    SetD8(original);
    return restored;
#else
    return true;
#endif
}

void CheckJumps()
{
    volatile int passes = 0;
    const int first = setjmp(jump_target);
    passes = passes + 1;
    if (first == 0)
    {
        longjmp(jump_target, 0);
    }
    Check(first == 1 && passes == 2, "longjmp with 0 returns 1");

    const int second = setjmp(jump_target);
    if (second == 0)
    {
        JumpFromOuter();
    }
    Check(second == 7, "longjmp out of nested calls");
    Check(LongjmpRestoresVectorRegisters(), "longjmp restores callee-saved vector registers");
}

bool WriteAll(int descriptor, const char* text)
{
    const auto length = static_cast<ssize_t>(strlen(text));
    return write(descriptor, text, strlen(text)) == length;
}

void CheckConsoleDescriptors()
{
    Check(write(STDOUT_FILENO, "", 0) == 0, "empty write");
    Check(WriteAll(STDOUT_FILENO, "libctest: standard output works\n"), "write to stdout");
    Check(WriteAll(STDERR_FILENO, "libctest: standard error works\n"), "write to stderr");

    // The smoke test types a line at this prompt. A short read leaves the rest of the line for
    // the next one.
    Check(WriteAll(STDOUT_FILENO, "> "), "write the prompt");
    char line[64];
    Check(read(STDIN_FILENO, line, 5) == 5 && memcmp(line, "typed", 5) == 0, "short console read");
    const ssize_t rest = read(STDIN_FILENO, line, sizeof(line));
    Check(rest == 12 && memcmp(line, " into stdin\n", 12) == 0, "rest of the console line");
    // The prompt has no newline, so it shows only because reading stdin flushes stdout.
    printf("> ");
    Check(fgets(line, sizeof(line), stdin) != nullptr && strcmp(line, "read by fgets\n") == 0,
          "fgets from stdin");
    printf("> ");
    int number = 0;
    char word[16];
    Check(scanf("%d %15s", &number, word) == 2 && number == 42 && strcmp(word, "answer") == 0,
          "scanf from stdin");

    struct stat status;
    Check(fstat(STDOUT_FILENO, &status) == 0 && S_ISCHR(status.st_mode), "fstat on stdout");
    errno = 0;
    Check(read(99, line, 1) == -1 && errno == EBADF, "read from a bad descriptor");
    errno = 0;
    Check(write(STDOUT_FILENO, reinterpret_cast<const void*>(KernelAddress), 4) == -1 &&
              errno == EFAULT,
          "write from kernel memory");
    Check(close(STDIN_FILENO) == 0, "close stdin");
    errno = 0;
    Check(read(STDIN_FILENO, line, 1) == -1 && errno == EBADF, "read a closed stdin");
    errno = 0;
    Check(close(STDIN_FILENO) == -1 && errno == EBADF, "close stdin twice");
    // The console is one open file behind 0, 1 and 2, so a copy of stdout is stdin again.
    Check(dup2(STDOUT_FILENO, STDIN_FILENO) == STDIN_FILENO && isatty(STDIN_FILENO),
          "dup2 puts the console back on stdin");
}

void CheckFileStatus()
{
    struct stat status;
    Check(stat("/system/hello.txt", &status) == 0 && S_ISREG(status.st_mode) &&
              status.st_size == 29 && (status.st_mode & 0222) == 0,
          "stat a read-only file");
    Check(stat("/home", &status) == 0 && S_ISDIR(status.st_mode) && (status.st_mode & 0200) != 0,
          "stat a directory");
    errno = 0;
    Check(stat("/no/such/file", &status) == -1 && errno == ENOENT, "stat a missing file");
    errno = 0;
    Check(fstat(42, &status) == -1 && errno == EBADF, "fstat a bad descriptor");
}

void CheckProcessIds()
{
    const pid_t self = getpid();
    const pid_t parent = getppid();
    Check(self > 0 && parent > 0 && self != parent, "getpid and getppid");
}

bool EnvironHas(const char* entry)
{
    for (char** cursor = environ; *cursor != nullptr; ++cursor)
    {
        if (strcmp(*cursor, entry) == 0)
        {
            return true;
        }
    }
    return false;
}

void CheckEnvironment()
{
    // init.conf sets these, and the shell passes them on.
    const char* home = getenv("HOME");
    Check(home != nullptr && strcmp(home, "/home") == 0, "inherited HOME");
    Check(EnvironHas("PATH=/bin:/sbin:/system:/opt/dev:/opt/bin"), "inherited PATH in environ");
    Check(getenv("NOT_SET") == nullptr, "missing variable");

    Check(setenv("FEATHER", "os", 0) == 0 && strcmp(getenv("FEATHER"), "os") == 0, "setenv");
    Check(setenv("FEATHER", "kept", 0) == 0 && strcmp(getenv("FEATHER"), "os") == 0,
          "setenv without overwrite");
    Check(setenv("FEATHER", "light", 1) == 0 && strcmp(getenv("FEATHER"), "light") == 0 &&
              EnvironHas("FEATHER=light") && !EnvironHas("FEATHER=os"),
          "setenv with overwrite");
    Check(setenv("HOME", getenv("HOME"), 1) == 0 && strcmp(getenv("HOME"), "/home") == 0,
          "setenv to its own value");
    errno = 0;
    Check(setenv("BAD=NAME", "x", 1) == -1 && errno == EINVAL, "setenv with '=' in the name");
    errno = 0;
    Check(setenv("", "x", 1) == -1 && errno == EINVAL, "setenv with an empty name");
    static char large[FeatherOS::User::MaximumEnvironmentSize + 64];
    memset(large, 'x', sizeof(large) - 1);
    errno = 0;
    Check(setenv("LARGE", large, 1) == -1 && errno == ENOMEM, "setenv past the size limit");
    Check(unsetenv("FEATHER") == 0 && getenv("FEATHER") == nullptr &&
              EnvironHas("PATH=/bin:/sbin:/system:/opt/dev:/opt/bin"),
          "unsetenv");
    Check(unsetenv("FEATHER") == 0, "unsetenv a missing variable");
}

int live_objects = 0;

struct Counted
{
    Counted()
    {
        ++live_objects;
    }
    ~Counted()
    {
        --live_objects;
    }
    int value = 7;
};

uint64_t ProgramBreak()
{
    return FeatherOS::User::ExtendHeap(0);
}

bool Filled(const unsigned char* bytes, size_t count, unsigned char value)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (bytes[index] != value)
        {
            return false;
        }
    }
    return true;
}

void CheckAllocation()
{
    auto* first = static_cast<unsigned char*>(malloc(100));
    Check(first != nullptr && reinterpret_cast<uintptr_t>(first) % 16 == 0, "malloc aligns");
    memset(first, 0xAB, 100);
    Check(malloc_usable_size(first) >= 100 && malloc_usable_size(nullptr) == 0,
          "malloc_usable_size");
    auto* grown = static_cast<unsigned char*>(realloc(first, 5000));
    Check(grown != nullptr && Filled(grown, 100, 0xAB), "realloc keeps the contents");
    memset(grown, 0xCD, 5000);
    free(grown);
    auto* zeroed = static_cast<unsigned char*>(calloc(50, 100));
    Check(zeroed != nullptr && Filled(zeroed, 5000, 0), "calloc zeroes reused memory");
    free(zeroed);
    void* aligned = nullptr;
    Check(posix_memalign(&aligned, 4096, 100) == 0 &&
              reinterpret_cast<uintptr_t>(aligned) % 4096 == 0,
          "posix_memalign aligns");
    free(aligned);
    Check(posix_memalign(&aligned, 24, 100) == EINVAL && posix_memalign(&aligned, 4, 100) == EINVAL,
          "posix_memalign rejects bad alignments");
    unsigned char random_bytes[600] = {};
    arc4random_buf(random_bytes, sizeof(random_bytes));
    Check(!Filled(random_bytes, sizeof(random_bytes), 0), "arc4random_buf fills the buffer");
    Check(realloc(malloc(10), 0) == nullptr, "realloc to 0 frees");
    void* from_null = realloc(nullptr, 32);
    Check(from_null != nullptr, "realloc of nullptr allocates");
    free(from_null);
    free(nullptr);

    char* copy = strdup("feather");
    Check(copy != nullptr && strcmp(copy, "feather") == 0, "strdup");
    free(copy);
    copy = strndup("featheros", 7);
    Check(copy != nullptr && strcmp(copy, "feather") == 0, "strndup");
    free(copy);

    errno = 0;
    Check(malloc(SIZE_MAX) == nullptr && errno == ENOMEM, "malloc too large");
    errno = 0;
    Check(calloc(SIZE_MAX / 2, 4) == nullptr && errno == ENOMEM, "calloc overflow");

    auto* object = new Counted;
    Check(live_objects == 1 && object->value == 7, "new runs the constructor");
    delete object;
    auto* objects = new Counted[5];
    Check(live_objects == 5, "new[] constructs each element");
    delete[] objects;
    Check(live_objects == 0, "delete and delete[] run destructors");
}

void CheckHeapReuse()
{
    // Freeing the pieces leaves one large free block at the end of the heap, which goes back to
    // the kernel; the host tests check the merging itself.
    constexpr size_t Pieces = 32;
    constexpr size_t PieceSize = 64 * 1024;
    void* pieces[Pieces];
    for (void*& piece : pieces)
    {
        piece = malloc(PieceSize);
        Check(piece != nullptr, "allocating 2 MiB in pieces");
        memset(piece, 0x11, PieceSize);
    }
    const uint64_t break_with_pieces = ProgramBreak();
    for (void* piece : pieces)
    {
        free(piece);
    }
    Check(ProgramBreak() + Pieces * PieceSize / 2 < break_with_pieces,
          "freeing the pieces returns their memory");
    void* whole = malloc(Pieces * PieceSize - 4096);
    Check(whole != nullptr && ProgramBreak() <= break_with_pieces + 64 * 1024,
          "the returned memory can be allocated again");
    free(whole);
    const uint64_t settled_break = ProgramBreak();
    for (int round = 0; round < 200; ++round)
    {
        free(malloc(8000));
    }
    Check(ProgramBreak() == settled_break, "repeated allocations reuse memory");

    // More than the 16384-page limit fails without using up pages, so the heap can still grow.
    errno = 0;
    Check(malloc(128 * 1024 * 1024) == nullptr && errno == ENOMEM, "malloc past the page limit");
    void* larger = malloc(Pieces * PieceSize + 256 * 1024);
    Check(larger != nullptr && ProgramBreak() > settled_break,
          "the heap grows after a failed request");
    free(larger);
}

constexpr char StreamFile[] = "/LIBCTEST.TXT";

void CheckFormatting()
{
    char text[64];
    Check(snprintf(text, sizeof(text), "%s-%05d-%#x", "id", 42, 255) == 13 &&
              strcmp(text, "id-00042-0xff") == 0,
          "snprintf");
    Check(snprintf(text, 4, "%d", 123456) == 6 && strcmp(text, "123") == 0, "snprintf truncates");
    Check(sprintf(text, "%c%c", 'o', 'k') == 2 && strcmp(text, "ok") == 0, "sprintf");
    Check(printf("libctest: printf %s %d\n", "works", 7) == 25, "printf");
    Check(dprintf(STDOUT_FILENO, "libctest: dprintf %u\n", 3U) == 20, "dprintf");
    Check(fprintf(stderr, "libctest: fprintf to stderr\n") == 28, "fprintf to stderr");
    errno = ENOENT;
    perror("libctest: perror");
    Check(puts("libctest: puts works") == 0, "puts");
}

void CheckFileStreams()
{
    FILE* file = fopen(StreamFile, "w");
    Check(file != nullptr, "fopen for writing");
    Check(fputs("first line\n", file) == 0 && fprintf(file, "%d,%d\n", 1, 2) == 4 &&
              fputc('Z', file) == 'Z',
          "writing a stream");
    Check(ftell(file) == 16, "ftell while writing");
    Check(fclose(file) == 0, "fclose flushes");

    char text[64];
    file = fopen(StreamFile, "r");
    Check(file != nullptr && fgets(text, sizeof(text), file) != nullptr &&
              strcmp(text, "first line\n") == 0,
          "fgets");
    Check(fgetc(file) == '1' && ungetc('1', file) == '1' && fgetc(file) == '1', "ungetc");
    Check(ftell(file) == 12, "ftell while reading");
    char rest[8];
    Check(fread(rest, 1, sizeof(rest), file) == 4 && memcmp(rest, ",2\nZ", 4) == 0,
          "fread to the end");
    Check(feof(file) && !ferror(file), "end of file");
    Check(fseek(file, -1, SEEK_END) == 0 && fgetc(file) == 'Z', "fseek from the end");
    rewind(file);
    Check(fgetc(file) == 'f' && !feof(file), "rewind");
    Check(fseek(file, 6, SEEK_SET) == 0 && fgets(text, 5, file) != nullptr &&
              strcmp(text, "line") == 0,
          "fgets stops at its size");
    Check(fputc('x', file) == EOF && ferror(file), "writing a read-only stream");
    clearerr(file);
    Check(!ferror(file) && fclose(file) == 0, "clearerr");

    file = fopen(StreamFile, "a");
    Check(file != nullptr && fseek(file, 0, SEEK_SET) == 0 && fputs("+end", file) == 0 &&
              fclose(file) == 0,
          "appending after a seek");
    file = fopen(StreamFile, "r");
    char* line = nullptr;
    size_t capacity = 0;
    int lines = 0;
    bool last_line_matches = false;
    while (getline(&line, &capacity, file) > 0)
    {
        ++lines;
        last_line_matches = strcmp(line, "Z+end") == 0;
    }
    Check(lines == 3 && last_line_matches, "getline");
    free(line);
    fclose(file);

    file = fopen(StreamFile, "w+");
    Check(file != nullptr && fputs("abc", file) == 0, "fopen w+");
    rewind(file);
    Check(fgetc(file) == 'a' && fputc('X', file) == 'X' && fseek(file, 0, SEEK_SET) == 0 &&
              fgets(text, sizeof(text), file) != nullptr && strcmp(text, "aXc") == 0,
          "switching between reading and writing");
    FILE* second = fopen(StreamFile, "a");
    Check(second == nullptr && errno == EBUSY, "a second writer");
    fclose(file);

    errno = 0;
    Check(fopen("/missing/file.txt", "r") == nullptr && errno == ENOENT, "fopen a missing file");
    errno = 0;
    Check(fopen("/system/hello.txt", "w") == nullptr && errno == EROFS, "fopen read-only");
    errno = 0;
    Check(fopen(StreamFile, "q") == nullptr && errno == EINVAL, "fopen with a bad mode");
    errno = 0;
    Check(fseek(stdout, 0, SEEK_SET) == -1 && errno == ESPIPE, "fseek on the console");
    Check(fileno(stdin) == 0 && fileno(stderr) == 2, "fileno");
    Check(remove(StreamFile) == 0, "remove");
    errno = 0;
    Check(remove(StreamFile) == -1 && errno == ENOENT, "remove a missing file");
}

constexpr char WorkDirectory[] = "/home/libcwork";

void CheckDescriptorFiles()
{
    const int descriptor = open("/home/LIBCRAW.TXT", O_RDWR | O_CREAT | O_TRUNC, 0644);
    Check(descriptor >= 3 && write(descriptor, "0123456789", 10) == 10, "open and write");
    Check(lseek(descriptor, 0, SEEK_CUR) == 10 && lseek(descriptor, -4, SEEK_END) == 6 &&
              lseek(descriptor, 2, SEEK_SET) == 2,
          "lseek origins");
    char bytes[4];
    Check(read(descriptor, bytes, 3) == 3 && memcmp(bytes, "234", 3) == 0, "read after lseek");
    errno = 0;
    Check(lseek(descriptor, 11, SEEK_SET) == -1 && errno == EINVAL, "lseek past the end");
    struct stat status;
    Check(fstat(descriptor, &status) == 0 && status.st_size == 10 && !isatty(descriptor),
          "fstat a file");
    Check(close(descriptor) == 0, "close");

    errno = 0;
    Check(open("/home/LIBCRAW.TXT", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST,
          "O_EXCL on an existing file");
    const int appender = open("/home/LIBCRAW.TXT", O_WRONLY | O_APPEND);
    Check(appender >= 3 && lseek(appender, 0, SEEK_SET) == 0 && write(appender, "AB", 2) == 2 &&
              close(appender) == 0,
          "O_APPEND after lseek");
    Check(stat("/home/LIBCRAW.TXT", &status) == 0 && status.st_size == 12,
          "O_APPEND wrote at the end");
    errno = 0;
    Check(open("/home/LIBCRAW.TXT", O_RDONLY | 0x40000) == -1 && errno == EINVAL,
          "open with an unknown flag");
    errno = 0;
    Check(lseek(STDOUT_FILENO, 0, SEEK_SET) == -1 && errno == ESPIPE, "lseek on the console");
    Check(isatty(STDOUT_FILENO) == 1, "isatty on the console");
    struct winsize window = {};
    Check(ioctl(STDOUT_FILENO, TIOCGWINSZ, &window) == 0 && window.ws_row >= 1 &&
              window.ws_col >= 1,
          "ioctl reads the console size");
    struct winsize same = {};
    Check(tcgetwinsize(STDOUT_FILENO, &same) == 0 && same.ws_row == window.ws_row &&
              same.ws_col == window.ws_col,
          "tcgetwinsize reads the console size");
    errno = 0;
    Check(ioctl(STDOUT_FILENO, 0x1234, &window) == -1 && errno == EINVAL,
          "ioctl with an unknown request");
    const int text = open("/system/hello.txt", O_RDONLY);
    errno = 0;
    Check(text >= 3 && ioctl(text, TIOCGWINSZ, &window) == -1 && errno == ENOTTY &&
              close(text) == 0,
          "ioctl on a file");
    errno = 0;
    Check(tcgetwinsize(-1, &same) == -1 && errno == EBADF, "tcgetwinsize on a bad descriptor");
    Check(access("/system/hello.txt", R_OK) == 0, "access to read");
    errno = 0;
    Check(access("/system/hello.txt", W_OK) == -1 && errno == EROFS, "access to write");
    Check(unlink("/home/LIBCRAW.TXT") == 0, "unlink");
    errno = 0;
    Check(unlink("/home/LIBCRAW.TXT") == -1 && errno == ENOENT, "unlink a missing file");
}

void CheckFixedParameterCalls()
{
    const char* path = "/home/LIBCFIX.TXT";
    const int descriptor = featheros_open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    Check(descriptor >= 3 && write(descriptor, "fixed", 5) == 5 && close(descriptor) == 0,
          "featheros_open creates a file");
    errno = 0;
    Check(featheros_open(path, O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST,
          "featheros_open with O_EXCL");
    char saved[PATH_MAX];
    Check(getcwd(saved, sizeof(saved)) != nullptr && chdir("/home") == 0, "chdir for openat");
    const int reader = openat(AT_FDCWD, "LIBCFIX.TXT", O_RDONLY);
    Check(chdir(saved) == 0, "chdir back after openat");
    char bytes[8] = {};
    Check(reader >= 3 && read(reader, bytes, sizeof(bytes)) == 5 && memcmp(bytes, "fixed", 5) == 0,
          "openat relative to the working directory");
    errno = 0;
    Check(featheros_openat(reader, "LIBCFIX.TXT", O_RDONLY, 0) == -1 && errno == ENOTDIR,
          "openat relative to a file");
    errno = 0;
    Check(featheros_openat(-1, "LIBCFIX.TXT", O_RDONLY, 0) == -1 && errno == EBADF,
          "openat relative to a bad descriptor");
    const int absolute = featheros_openat(reader, path, O_RDONLY, 0);
    Check(absolute >= 3 && close(absolute) == 0, "openat with an absolute path");

    Check(featheros_fcntl(reader, F_SETFD, FD_CLOEXEC) == 0 &&
              featheros_fcntl(reader, F_GETFD, 0) == FD_CLOEXEC &&
              featheros_fcntl(reader, F_GETFL, 0) == O_RDONLY,
          "featheros_fcntl");
    errno = 0;
    Check(featheros_fcntl(reader, 9999, 0) == -1 && errno == EINVAL,
          "featheros_fcntl with an unknown command");
    struct winsize window = {};
    Check(featheros_ioctl(STDOUT_FILENO, TIOCGWINSZ, &window) == 0 && window.ws_col >= 1,
          "featheros_ioctl reads the console size");
    errno = 0;
    Check(featheros_ioctl(reader, TIOCGWINSZ, &window) == -1 && errno == ENOTTY,
          "featheros_ioctl on a file");
    Check(close(reader) == 0 && unlink(path) == 0, "remove the openat file");

    featheros_format_argument arguments[3] = {};
    arguments[0].type = FEATHEROS_FORMAT_STRING;
    arguments[0].value.string = "id";
    arguments[1].type = FEATHEROS_FORMAT_SIGNED;
    arguments[1].value.signed_value = -42;
    arguments[2].type = FEATHEROS_FORMAT_DOUBLE;
    arguments[2].value.double_value = 2.5;
    char text[32];
    Check(featheros_format(text, sizeof(text), "%s %05d %.1f %d", arguments, 3) == 15 &&
              strcmp(text, "id -0042 2.5 %d") == 0,
          "featheros_format");
    Check(featheros_format(text, 4, "%s %05d", arguments, 2) == 8 && strcmp(text, "id ") == 0,
          "featheros_format truncates");
    Check(featheros_format(nullptr, 0, "%s", arguments, 1) == 2, "featheros_format measures");
}

bool CreateEmpty(const char* path)
{
    const int descriptor = open(path, O_CREAT | O_WRONLY, 0644);
    return descriptor >= 0 && close(descriptor) == 0;
}

void CheckDirectoryCursor()
{
    namespace User = FeatherOS::User;
    char folder[PATH_MAX];
    snprintf(folder, sizeof(folder), "%s/cursor", WorkDirectory);
    char name[PATH_MAX + 16];
    bool made = mkdir(folder, 0755) == 0;
    constexpr int Names = 40;
    for (int number = 0; number < Names; ++number)
    {
        snprintf(name, sizeof(name), "%s/f%d", folder, number);
        made = made && CreateEmpty(name);
    }
    Check(made, "a folder of more than two readdir batches");

    // Each name goes as soon as it is seen, so a walk by position would skip names.
    DIR* listing = opendir(folder);
    int seen[Names] = {};
    errno = 0;
    for (const struct dirent* entry = readdir(listing); entry != nullptr; entry = readdir(listing))
    {
        const int number = atoi(entry->d_name + 1);
        if (number >= 0 && number < Names)
        {
            ++seen[number];
        }
        snprintf(name, sizeof(name), "%s/%s", folder, entry->d_name);
        unlink(name);
    }
    bool once = errno == 0;
    for (const int times : seen)
    {
        once = once && times == 1;
    }
    Check(once, "readdir under removals gives each name once");

    User::DirectoryEntry entry{};
    User::DirectoryRead read{0, reinterpret_cast<uint64_t>(&entry), 1};
    auto* const bad = reinterpret_cast<User::DirectoryRead*>(uint64_t{8});
    Check(User::ReadDirectoryEntries(folder, bad) == User::SyscallErrorBadAddress,
          "a bad directory request pointer");
    snprintf(name, sizeof(name), "%s/one", folder);
    Check(CreateEmpty(name), "one name");
    read.entries = 8;
    Check(User::ReadDirectoryEntries(folder, &read) == User::SyscallErrorBadAddress &&
              read.cursor == 0,
          "a bad directory entry pointer");
    read.entries = reinterpret_cast<uint64_t>(&entry);
    read.capacity = 0;
    Check(User::ReadDirectoryEntries(folder, &read) == User::SyscallErrorInvalidArgument,
          "a directory capacity of 0");
    // Taken as 64, and all of those must be writable.
    static User::DirectoryEntry batch[User::MaximumDirectoryBatch];
    read.entries = reinterpret_cast<uint64_t>(batch);
    read.capacity = uint64_t{1} << 31;
    Check(User::ReadDirectoryEntries(folder, &read) == 1 && strcmp(batch[0].name, "one") == 0 &&
              User::ReadDirectoryEntries(folder, &read) == 0,
          "a directory capacity of 2^31");

    rewinddir(listing);
    Check(unlink(name) == 0 && rmdir(folder) == 0 && CreateEmpty(folder), "a file for a folder");
    errno = 0;
    Check(readdir(listing) == nullptr && errno == ENOTDIR, "a readdir error is not the end");
    Check(unlink(folder) == 0, "unlink");
    rewinddir(listing);
    errno = 0;
    Check(readdir(listing) == nullptr && errno == 0 && closedir(listing) == 0,
          "a removed directory ends");
}

void CheckDirectories()
{
    char directory[PATH_MAX];
    Check(getcwd(directory, sizeof(directory)) != nullptr, "getcwd");
    char original[PATH_MAX];
    strcpy(original, directory);
    Check(mkdir(WorkDirectory, 0755) == 0, "mkdir");
    errno = 0;
    Check(mkdir(WorkDirectory, 0755) == -1 && errno == EEXIST, "mkdir an existing directory");
    Check(chdir(WorkDirectory) == 0 && getcwd(directory, sizeof(directory)) != nullptr &&
              strcmp(directory, WorkDirectory) == 0,
          "chdir");
    errno = 0;
    Check(getcwd(directory, 4) == nullptr && errno == ERANGE, "getcwd with a small buffer");
    FILE* file = fopen("note.txt", "w");
    Check(file != nullptr && fputs("hi", file) == 0 && fclose(file) == 0,
          "a file relative to the working directory");

    DIR* listing = opendir(".");
    Check(listing != nullptr && chdir("/") == 0, "opendir");
    const struct dirent* entry = readdir(listing);
    Check(entry != nullptr && strcmp(entry->d_name, "note.txt") == 0 && entry->d_type == DT_REG,
          "readdir after a chdir");
    struct stat note_status;
    Check(entry != nullptr && stat("/home/libcwork/note.txt", &note_status) == 0 &&
              entry->d_ino == note_status.st_ino && note_status.st_ino != 0 &&
              note_status.st_nlink == 1 && (note_status.st_mode & 07777) == 0644,
          "d_ino is stat's st_ino");
    Check(readdir(listing) == nullptr, "readdir at the end");
    rewinddir(listing);
    Check(readdir(listing) != nullptr && closedir(listing) == 0, "rewinddir");

    listing = opendir("/system");
    bool found = false;
    for (const struct dirent* system_entry = readdir(listing); system_entry != nullptr;
         system_entry = readdir(listing))
    {
        found = found || strcmp(system_entry->d_name, "hello.txt") == 0;
    }
    Check(found && closedir(listing) == 0, "listing /system");
    errno = 0;
    Check(opendir("/no/such/directory") == nullptr && errno == ENOENT, "opendir a missing one");
    errno = 0;
    Check(opendir("/system/hello.txt") == nullptr && errno == ENOTDIR, "opendir a file");

    errno = 0;
    Check(rmdir(WorkDirectory) == -1 && errno == ENOTEMPTY, "rmdir a non-empty directory");
    Check(chdir(WorkDirectory) == 0 && unlink("note.txt") == 0 && chdir(original) == 0,
          "unlink relative to the working directory");
    CheckDirectoryCursor();
    Check(rmdir(WorkDirectory) == 0, "rmdir");
}

constexpr char ModesDirectory[] = "/home/libcmodes";

// Permission bits of what path names, or -1.
long ModeOf(const char* path, bool follow = true)
{
    struct stat status;
    return (follow ? stat(path, &status) : lstat(path, &status)) == 0
               ? static_cast<long>(status.st_mode & 07777)
               : -1;
}

bool OwnedBy(const char* path, uid_t user, gid_t group, bool follow = true)
{
    struct stat status;
    return (follow ? stat(path, &status) : lstat(path, &status)) == 0 && status.st_uid == user &&
           status.st_gid == group;
}

int CreateFile(const char* path, int flags, mode_t mode)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT | flags, mode);
    return descriptor < 0 ? -1 : close(descriptor);
}

bool WriteAccountFile(const char* path, const char* text)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (descriptor < 0)
    {
        return false;
    }
    const bool written =
        write(descriptor, text, strlen(text)) == static_cast<ssize_t>(strlen(text));
    return close(descriptor) == 0 && written;
}

// The real files belong to init: where there are none, the lookups read files written here, and
// where there are, the test disk's accounts (tools/disk_accounts.py). Both make seven checks.
void CheckStoredAccountLookups()
{
    const passwd* user = getpwnam("feather");
    Check(user != nullptr && strcmp(user->pw_name, "feather") == 0 && user->pw_uid == 1000 &&
              user->pw_gid == 1000 && strcmp(user->pw_gecos, "Feather User") == 0 &&
              strcmp(user->pw_dir, "/home/feather") == 0 &&
              strcmp(user->pw_shell, "/system/shell") == 0 && strcmp(user->pw_passwd, "x") == 0,
          "stored getpwnam");
    user = getpwuid(0);
    Check(user != nullptr && strcmp(user->pw_name, "root") == 0 && getpwuid(7) == nullptr &&
              getpwnam("nobody") == nullptr,
          "stored getpwuid");
    const group* admins = getgrnam("admin");
    Check(admins != nullptr && admins->gr_gid == 100 && admins->gr_mem[0] != nullptr &&
              strcmp(admins->gr_mem[0], "feather") == 0 && admins->gr_mem[1] == nullptr,
          "stored getgrnam");
    admins = getgrgid(0);
    Check(admins != nullptr && strcmp(admins->gr_name, "root") == 0 &&
              admins->gr_mem[0] == nullptr && getgrgid(5) == nullptr,
          "stored getgrgid");
    user = getpwuid(1000);
    admins = getgrgid(1000);
    Check(user != nullptr && strcmp(user->pw_name, "feather") == 0 && admins != nullptr &&
              strcmp(admins->gr_name, "feather") == 0,
          "stored lookups by the person's number");
    user = getpwnam("_dhcp");
    Check(user != nullptr && user->pw_uid == 10 && getpwuid(21) != nullptr &&
              strcmp(getpwuid(21)->pw_name, "_greeter") == 0,
          "stored service accounts");
    Check(access("/etc/passwd", F_OK) == 0 && access("/etc/group", F_OK) == 0 &&
              getpwnam("feather") != nullptr,
          "the lookups leave the account files");
}

void CheckAccountLookups()
{
    if (access("/etc/passwd", F_OK) == 0 || access("/etc/group", F_OK) == 0)
    {
        CheckStoredAccountLookups();
        return;
    }
    Check(getpwnam("feather") == nullptr && getpwuid(0) == nullptr &&
              getgrnam("admin") == nullptr && getgrgid(0) == nullptr,
          "no account files, no lookups");
    Check(WriteAccountFile("/etc/passwd",
                           "root:x:0:0:Root:/:/system/shell\n"
                           "broken line\n"
                           "feather:x:1000:100:Feather User:/home/feather:/system/shell\n") &&
              WriteAccountFile("/etc/group", "root:x:0:\nadmin:x:100:feather,alice\n"),
          "write the account files");
    const passwd* user = getpwnam("feather");
    Check(user != nullptr && strcmp(user->pw_name, "feather") == 0 && user->pw_uid == 1000 &&
              user->pw_gid == 100 && strcmp(user->pw_gecos, "Feather User") == 0 &&
              strcmp(user->pw_dir, "/home/feather") == 0 &&
              strcmp(user->pw_shell, "/system/shell") == 0 && strcmp(user->pw_passwd, "x") == 0,
          "getpwnam");
    user = getpwuid(0);
    Check(user != nullptr && strcmp(user->pw_name, "root") == 0 && getpwuid(7) == nullptr &&
              getpwnam("nobody") == nullptr,
          "getpwuid");
    const group* admins = getgrnam("admin");
    Check(admins != nullptr && admins->gr_gid == 100 && admins->gr_mem[0] != nullptr &&
              strcmp(admins->gr_mem[0], "feather") == 0 &&
              strcmp(admins->gr_mem[1], "alice") == 0 && admins->gr_mem[2] == nullptr,
          "getgrnam");
    admins = getgrgid(0);
    Check(admins != nullptr && strcmp(admins->gr_name, "root") == 0 &&
              admins->gr_mem[0] == nullptr && getgrgid(5) == nullptr,
          "getgrgid");
    Check(unlink("/etc/passwd") == 0 && unlink("/etc/group") == 0 && getpwnam("feather") == nullptr,
          "remove the account files");
}

void CheckFileModes()
{
    const mode_t inherited = umask(0);
    Check(inherited == 022, "the file mask starts at 022");
    Check(umask(077) == 0 && umask(07777) == 077 && umask(022) == 0777,
          "umask returns the previous mask and keeps 0777");
    Check(mkdir(ModesDirectory, 0777) == 0 && ModeOf(ModesDirectory) == 0755,
          "mkdir under the file mask");
    Check(chdir(ModesDirectory) == 0, "chdir to the modes directory");

    Check(CreateFile("a", 0, 0666) == 0 && ModeOf("a") == 0644, "open O_CREAT under mask 022");
    Check(CreateFile("b", 0, 04755) == 0 && ModeOf("b") == 0755, "set-id bits of a new file go");
    Check(CreateFile("none", 0, 0) == 0 && ModeOf("none") == 0, "a mode of 0 is a mode");
    const int created = creat("c", 0600);
    Check(created >= 0 && close(created) == 0 && ModeOf("c") == 0600, "creat");
    Check(mkdir("d", 01777) == 0 && ModeOf("d") == 0755, "mkdir drops the sticky bit under 022");
    const int through_at = openat(AT_FDCWD, "e", O_WRONLY | O_CREAT, 0664);
    Check(through_at >= 0 && close(through_at) == 0 && ModeOf("e") == 0644, "openat");
    const int fixed = featheros_open("f", O_WRONLY | O_CREAT, 0640);
    Check(fixed >= 0 && close(fixed) == 0 && ModeOf("f") == 0640, "featheros_open");

    umask(0);
    Check(CreateFile("g", 0, 0666) == 0 && ModeOf("g") == 0666 && mkdir("h", 0777) == 0 &&
              ModeOf("h") == 0777,
          "mask 0 keeps the whole mode");
    umask(077);
    Check(CreateFile("i", 0, 0666) == 0 && ModeOf("i") == 0600 && mkdir("j", 0777) == 0 &&
              ModeOf("j") == 0700,
          "mask 077");
    umask(022);

    Check(CreateFile("a", 0, 0600) == 0 && ModeOf("a") == 0644,
          "O_CREAT on an existing file keeps its mode");
    const int plain = open("a", O_RDONLY);
    struct stat status;
    Check(plain >= 0 && fstat(plain, &status) == 0 && close(plain) == 0,
          "open without O_CREAT reads no mode");

    Check(chmod("a", 0600) == 0 && ModeOf("a") == 0600, "chmod");
    Check(chmod("a", 0100755) == 0 && ModeOf("a") == 0755, "chmod ignores the type bits");
    Check(chmod("a", 04755) == 0 && ModeOf("a") == 04755, "chmod sets a set-user-ID bit");
    Check(chmod("a", 0644) == 0 && ModeOf("a") == 0644, "chmod clears it");
    errno = 0;
    Check(chmod("missing", 0644) == -1 && errno == ENOENT, "chmod of a missing file");
    errno = 0;
    Check(chmod("/system/hello.txt", 0600) == -1 && errno == EROFS, "chmod on a read-only mount");
    Check(symlink("a", "ln") == 0 && chmod("ln", 0640) == 0 && ModeOf("a") == 0640 &&
              ModeOf("ln", false) == 0777,
          "chmod follows a link");

    Check(chown("a", 1000, 100) == 0 && OwnedBy("a", 1000, 100), "chown");
    Check(chown("a", static_cast<uid_t>(-1), 5) == 0 && OwnedBy("a", 1000, 5), "chown keeps a uid");
    Check(chown("a", 7, static_cast<gid_t>(-1)) == 0 && OwnedBy("a", 7, 5), "chown keeps a gid");
    Check(chmod("a", 04755) == 0 &&
              chown("a", static_cast<uid_t>(-1), static_cast<gid_t>(-1)) == 0 &&
              ModeOf("a") == 04755,
          "chown with both ids kept changes nothing");
    Check(chown("a", 7, 5) == 0 && ModeOf("a") == 0755,
          "chown naming the present ids clears set-id");
    Check(lchown("ln", 11, 12) == 0 && OwnedBy("ln", 11, 12, false) && OwnedBy("a", 7, 5),
          "lchown changes the link");
    Check(chown("ln", 21, 22) == 0 && OwnedBy("a", 21, 22) && OwnedBy("ln", 11, 12, false),
          "chown follows the link");
    errno = 0;
    Check(chown("missing", 0, 0) == -1 && errno == ENOENT && lchown("missing", 0, 0) == -1 &&
              errno == ENOENT,
          "chown of a missing file");
    errno = 0;
    Check(chown("/system/hello.txt", 0, 0) == -1 && errno == EROFS, "chown on a read-only mount");

    const int held = open("a", O_RDONLY);
    Check(held >= 0, "a descriptor for fchmod");
    Check(fchmod(held, 0600) == 0 && ModeOf("a") == 0600, "fchmod");
    Check(fchmod(held, 04755) == 0 && ModeOf("a") == 04755, "fchmod sets a set-user-ID bit");
    Check(fchown(held, 7, 5) == 0 && OwnedBy("a", 7, 5) && ModeOf("a") == 0755,
          "fchown clears set-id");
    Check(fchown(held, static_cast<uid_t>(-1), 6) == 0 && OwnedBy("a", 7, 6), "fchown keeps a uid");
    Check(fchown(held, static_cast<uid_t>(-1), static_cast<gid_t>(-1)) == 0 && OwnedBy("a", 7, 6),
          "fchown with both ids kept changes nothing");
    Check(fchmod(held, 0755) == 0 && ModeOf("a") == 0755, "fchmod to the present mode");
    errno = 0;
    Check(fchmod(-1, 0600) == -1 && errno == EBADF && fchown(-1, 0, 0) == -1 && errno == EBADF,
          "fchmod and fchown of a bad descriptor");
    Check(seteuid(1000) == 0, "dropping to uid 1000");
    errno = 0;
    Check(fchmod(held, 0666) == -1 && errno == EPERM && ModeOf("a") == 0755,
          "fchmod by a non-owner is refused");
    errno = 0;
    Check(fchown(held, 1000, 6) == -1 && errno == EPERM && OwnedBy("a", 7, 6),
          "fchown by a non-owner is refused");
    Check(seteuid(0) == 0, "back to uid 0");
    Check(close(held) == 0, "closing it");
    const int readonly_file = open("/system/hello.txt", O_RDONLY);
    errno = 0;
    Check(readonly_file >= 0 && fchmod(readonly_file, 0600) == -1 && errno == EROFS &&
              close(readonly_file) == 0,
          "fchmod on a read-only mount");
    int pipe_ends[2];
    errno = 0;
    Check(pipe(pipe_ends) == 0 && fchmod(pipe_ends[0], 0600) == -1 && errno == EPERM &&
              close(pipe_ends[0]) == 0 && close(pipe_ends[1]) == 0,
          "fchmod of a pipe is refused");

    const auto close_to = [](time_t seconds, time_t expected)
    { return seconds >= expected - 3 && seconds <= expected + 3; };
    const auto times_of = [](const char* path, struct stat* status, bool follow = true)
    { return (follow ? stat(path, status) : lstat(path, status)) == 0; };
    struct stat stamped;
    const struct timespec stamp[2] = {{1000000000, 0}, {1100000000, 0}};
    Check(utimensat(AT_FDCWD, "a", stamp, 0) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 && stamped.st_mtim.tv_sec == 1100000000,
          "utimensat sets both times");
    Check(close_to(stamped.st_ctim.tv_sec, time(nullptr)), "utimensat updates the change time");
    const struct timespec omit_access[2] = {{0, UTIME_OMIT}, {1200000000, 0}};
    Check(utimensat(AT_FDCWD, "a", omit_access, 0) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 && stamped.st_mtim.tv_sec == 1200000000,
          "UTIME_OMIT keeps a time");
    const struct timespec omit_both[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
    Check(utimensat(AT_FDCWD, "a", omit_both, 0) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 && stamped.st_mtim.tv_sec == 1200000000,
          "two UTIME_OMIT change nothing");
    const struct timespec now_modify[2] = {{0, UTIME_OMIT}, {0, UTIME_NOW}};
    Check(utimensat(AT_FDCWD, "a", now_modify, 0) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 &&
              close_to(stamped.st_mtim.tv_sec, time(nullptr)),
          "UTIME_NOW takes the present time");
    Check(utimensat(AT_FDCWD, "a", stamp, 0) == 0 && utimensat(AT_FDCWD, "a", nullptr, 0) == 0 &&
              times_of("a", &stamped) && close_to(stamped.st_atim.tv_sec, time(nullptr)) &&
              close_to(stamped.st_mtim.tv_sec, time(nullptr)),
          "null times are now");
    const int timed = open("a", O_WRONLY);
    Check(timed >= 0 && futimens(timed, stamp) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 && stamped.st_mtim.tv_sec == 1100000000,
          "futimens");
    Check(futimens(timed, now_modify) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000000 &&
              close_to(stamped.st_mtim.tv_sec, time(nullptr)),
          "futimens with UTIME_NOW and UTIME_OMIT");
    errno = 0;
    Check(futimens(-1, stamp) == -1 && errno == EBADF && close(timed) == 0,
          "futimens of a bad descriptor");
    const struct timeval micro[2] = {{1000000100, 0}, {1000000200, 0}};
    Check(utimes("a", micro) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000100 && stamped.st_mtim.tv_sec == 1000000200,
          "utimes");
    const struct utimbuf buffer = {1000000300, 1000000400};
    Check(utime("a", &buffer) == 0 && times_of("a", &stamped) &&
              stamped.st_atim.tv_sec == 1000000300 && stamped.st_mtim.tv_sec == 1000000400,
          "utime");
    struct stat unchanged;
    const struct timespec link_stamp[2] = {{1300000000, 0}, {1300000000, 0}};
    Check(utimensat(AT_FDCWD, "ln", link_stamp, AT_SYMLINK_NOFOLLOW) == 0 &&
              times_of("ln", &stamped, false) && stamped.st_mtim.tv_sec == 1300000000 &&
              times_of("a", &unchanged) && unchanged.st_mtim.tv_sec == 1000000400,
          "AT_SYMLINK_NOFOLLOW sets the link's own times");
    const struct timespec bad_nanoseconds[2] = {{0, 1000000000}, {0, 0}};
    errno = 0;
    Check(utimensat(AT_FDCWD, "a", bad_nanoseconds, 0) == -1 && errno == EINVAL,
          "utimensat with tv_nsec out of range");
    errno = 0;
    Check(utimensat(AT_FDCWD, "missing", nullptr, 0) == -1 && errno == ENOENT,
          "utimensat of a missing file");
    errno = 0;
    Check(utimensat(AT_FDCWD, "a", nullptr, 0x2) == -1 && errno == EINVAL,
          "utimensat with an unknown flag");
    errno = 0;
    Check(utimensat(AT_FDCWD, "/system/hello.txt", stamp, 0) == -1 && errno == EROFS,
          "utimensat on a read-only mount");
    const int pipe_timed = pipe(pipe_ends);
    errno = 0;
    Check(pipe_timed == 0 && futimens(pipe_ends[0], stamp) == -1 && errno == EPERM &&
              close(pipe_ends[0]) == 0 && close(pipe_ends[1]) == 0,
          "futimens of a pipe is refused");
    const int read_only_timed = open("a", O_RDONLY);
    const int writable_timed = open("w", O_WRONLY | O_CREAT, 0666);
    Check(read_only_timed >= 0 && writable_timed >= 0 && fchmod(writable_timed, 0666) == 0,
          "descriptors for the non-owner time checks");
    Check(seteuid(1000) == 0, "dropping to uid 1000 again");
    errno = 0;
    Check(utimensat(AT_FDCWD, "a", stamp, 0) == -1 && errno == EPERM &&
              futimens(writable_timed, stamp) == -1 && errno == EPERM,
          "explicit times by a non-owner are refused");
    errno = 0;
    Check(futimens(read_only_timed, nullptr) == -1 && errno == EACCES,
          "futimens to now without write access is refused");
    Check(futimens(writable_timed, nullptr) == 0,
          "futimens to now with write access by a non-owner");
    errno = 0;
    Check(utimensat(AT_FDCWD, "a", nullptr, 0) == -1 && errno == EACCES,
          "utimensat to now of a file the caller cannot write is refused");
    Check(seteuid(0) == 0, "back to uid 0 after the time checks");
    Check(close(writable_timed) == 0 && close(read_only_timed) == 0 && unlink("w") == 0,
          "closing them");

    Check(symlink("nowhere", "dangling") == 0, "a dangling link");
    errno = 0;
    Check(open("dangling", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST &&
              ModeOf("nowhere") == -1,
          "O_EXCL on a dangling link");
    errno = 0;
    Check(open("dangling", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644) == -1 && errno == EEXIST,
          "O_EXCL | O_NOFOLLOW on a dangling link");
    errno = 0;
    Check(open("a", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST,
          "O_EXCL on a file");
    errno = 0;
    Check(open("d", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST,
          "O_EXCL on a directory");
    Check(CreateFile("k", O_EXCL, 0640) == 0 && ModeOf("k") == 0640, "O_EXCL creates");
    const int ignored = open("a", O_RDONLY | O_EXCL);
    Check(ignored >= 0 && close(ignored) == 0, "O_EXCL without O_CREAT does nothing");

    umask(0);
    posix_spawn_file_actions_t actions;
    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("modes"), nullptr};
    pid_t child = 0;
    int exit_status = -1;
    Check(posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "spawned",
                                               O_WRONLY | O_CREAT | O_TRUNC, 0600) == 0 &&
              posix_spawn(&child, "echo", &actions, nullptr, echo_arguments, environ) == 0 &&
              waitpid(child, &exit_status, 0) == child && WIFEXITED(exit_status) &&
              ModeOf("spawned") == 0600,
          "posix_spawn_file_actions_addopen passes its mode");
    Check(posix_spawn_file_actions_destroy(&actions) == 0, "destroying the file actions");
    umask(inherited);

    bool removed = true;
    const char* const files[] = {"a", "b", "c",    "e",  "f",        "g",
                                 "i", "k", "none", "ln", "dangling", "spawned"};
    for (const char* name : files)
    {
        if (unlink(name) != 0)
        {
            printf("libctest: unlink %s: %s\n", name, strerror(errno));
            removed = false;
        }
    }
    const char* const directories[] = {"d", "h", "j"};
    for (const char* name : directories)
    {
        if (rmdir(name) != 0)
        {
            printf("libctest: rmdir %s: %s\n", name, strerror(errno));
            removed = false;
        }
    }
    Check(removed, "removing the mode test files");
    Check(chdir("/") == 0 && rmdir(ModesDirectory) == 0, "removing the modes directory");
}

// PATH_MAX counts the terminator, so a path of PATH_MAX characters is too long and one of
// PATH_MAX - 1 fits; NAME_MAX limits each component.
void CheckPathLimits()
{
    static char path[PATH_MAX + 1];
    memset(path, 'x', PATH_MAX);
    path[0] = '/';
    path[PATH_MAX] = '\0';
    struct stat status;
    errno = 0;
    Check(stat(path, &status) == -1 && errno == ENAMETOOLONG, "stat of a PATH_MAX path");
    errno = 0;
    Check(open(path, O_RDONLY) == -1 && errno == ENAMETOOLONG, "open of a PATH_MAX path");
    for (size_t slash = 200; slash < PATH_MAX - 1; slash += 200)
    {
        path[slash] = '/';
    }
    path[PATH_MAX - 1] = '\0';
    errno = 0;
    Check(stat(path, &status) == -1 && errno == ENOENT, "a path of PATH_MAX - 1 fits");
    char original[PATH_MAX];
    errno = 0;
    Check(getcwd(original, sizeof(original)) != nullptr && chdir("/tmp") == 0 &&
              stat(path + 1, &status) == -1 && errno == ENAMETOOLONG && chdir(original) == 0,
          "a relative path too long once resolved");

    char name[sizeof("/tmp/") + NAME_MAX + 1] = "/tmp/";
    memset(name + 5, 'n', NAME_MAX + 1);
    name[sizeof(name) - 1] = '\0';
    errno = 0;
    Check(open(name, O_WRONLY | O_CREAT, 0644) == -1 && errno == ENAMETOOLONG,
          "a component over NAME_MAX");
    name[sizeof(name) - 2] = '\0';
    const int created = open(name, O_WRONLY | O_CREAT, 0644);
    Check(created >= 0 && close(created) == 0, "a component of NAME_MAX");
    DIR* listing = opendir("/tmp");
    bool listed = false;
    for (const struct dirent* entry = listing == nullptr ? nullptr : readdir(listing);
         entry != nullptr; entry = readdir(listing))
    {
        listed = listed || strcmp(entry->d_name, name + 5) == 0;
    }
    Check(listing != nullptr && listed && closedir(listing) == 0 && unlink(name) == 0,
          "readdir lists a NAME_MAX name whole");
}

// /tmp holds symbolic links but no hard links, and the ext2 root holds both.
void CheckSymbolicLinks()
{
    const int created = open("/tmp/libc-target.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    Check(created >= 0 && write(created, "linked", 6) == 6 && close(created) == 0,
          "a file to link to");
    Check(symlink("libc-target.txt", "/tmp/libc-link") == 0, "symlink");
    errno = 0;
    Check(symlink("elsewhere", "/tmp/libc-link") == -1 && errno == EEXIST,
          "symlink onto an existing name");
    struct stat followed;
    struct stat link_status;
    Check(stat("/tmp/libc-link", &followed) == 0 && S_ISREG(followed.st_mode) &&
              followed.st_size == 6,
          "stat follows a link");
    Check(lstat("/tmp/libc-link", &link_status) == 0 && S_ISLNK(link_status.st_mode) &&
              link_status.st_size == 15 && link_status.st_ino != followed.st_ino,
          "lstat describes the link");
    char target[PATH_MAX];
    Check(readlink("/tmp/libc-link", target, sizeof(target)) == 15 &&
              memcmp(target, "libc-target.txt", 15) == 0,
          "readlink");
    Check(readlink("/tmp/libc-link", target, 4) == 4 && memcmp(target, "libc", 4) == 0,
          "readlink cuts the target to the buffer");
    errno = 0;
    Check(readlink("/tmp/libc-target.txt", target, sizeof(target)) == -1 && errno == EINVAL,
          "readlink of a file");
    Check(readlinkat(AT_FDCWD, "/tmp/libc-link", target, sizeof(target)) == 15, "readlinkat");
    char resolved[PATH_MAX];
    Check(realpath("/tmp/../tmp//libc-link", resolved) != nullptr &&
              strcmp(resolved, "/tmp/libc-target.txt") == 0,
          "realpath resolves links and dots");
    char* allocated = realpath("/tmp/libc-link", nullptr);
    Check(allocated != nullptr && strcmp(allocated, "/tmp/libc-target.txt") == 0,
          "realpath allocates without a buffer");
    free(allocated);
    errno = 0;
    Check(realpath("/tmp/libc-missing", resolved) == nullptr && errno == ENOENT,
          "realpath of a missing file");

    Check(symlink("libc-loop-b", "/tmp/libc-loop-a") == 0 &&
              symlinkat("libc-loop-a", AT_FDCWD, "/tmp/libc-loop-b") == 0,
          "symlinks that form a loop");
    errno = 0;
    Check(open("/tmp/libc-loop-a", O_RDONLY) == -1 && errno == ELOOP, "a loop fails with ELOOP");
    Check(strcmp(strerror(ELOOP), "Too many levels of symbolic links") == 0, "strerror(ELOOP)");
    errno = 0;
    Check(open("/tmp/libc-link", O_RDONLY | O_NOFOLLOW) == -1 && errno == ELOOP,
          "O_NOFOLLOW refuses a link");
    errno = 0;
    Check(open("/tmp/libc-link", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST,
          "O_EXCL counts a link");
    errno = 0;
    Check(link("/tmp/libc-target.txt", "/tmp/libc-hard") == -1 && errno == EPERM,
          "link where hard links are not held");
    errno = 0;
    Check(link("/tmp/libc-target.txt", "/home/libc-hard") == -1 && errno == EXDEV,
          "link across filesystems");
    Check(symlink("x", "/home/libc-link") == 0 && unlink("/home/libc-link") == 0,
          "symlink on the ext2 root");
    errno = 0;
    Check(symlink("x", "/system/libc-link") == -1 && errno == EROFS,
          "symlink on a read-only filesystem");

    char original[PATH_MAX];
    Check(mkdir("/tmp/libc-dir", 0755) == 0 && symlink("/tmp/libc-dir", "/tmp/libc-dir-link") == 0,
          "a link to a directory");
    Check(getcwd(original, sizeof(original)) != nullptr && chdir("/tmp/libc-dir-link") == 0 &&
              getcwd(target, sizeof(target)) != nullptr && strcmp(target, "/tmp/libc-dir") == 0,
          "chdir through a link keeps the directory's own path");
    Check(chdir("..") == 0 && getcwd(target, sizeof(target)) != nullptr &&
              strcmp(target, "/tmp") == 0 && chdir(original) == 0,
          "chdir .. after a link");
    Check(unlink("/tmp/libc-link") == 0 && stat("/tmp/libc-target.txt", &followed) == 0,
          "unlink removes the link, not its target");
    Check(unlink("/tmp/libc-loop-a") == 0 && unlink("/tmp/libc-loop-b") == 0 &&
              unlink("/tmp/libc-dir-link") == 0 && rmdir("/tmp/libc-dir") == 0 &&
              unlink("/tmp/libc-target.txt") == 0,
          "remove the link test's files");
}

bool Put(const char* path, const char* text)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const size_t length = strlen(text);
    return descriptor >= 0 && write(descriptor, text, length) == static_cast<ssize_t>(length) &&
           close(descriptor) == 0;
}

bool Holds(const char* path, const char* text)
{
    char contents[64];
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    const ssize_t length = read(descriptor, contents, sizeof(contents) - 1);
    close(descriptor);
    return length >= 0 && static_cast<size_t>(length) == strlen(text) &&
           memcmp(contents, text, static_cast<size_t>(length)) == 0;
}

struct Named
{
    char text[PATH_MAX];
};

Named Join(const char* base, const char* name)
{
    Named path;
    snprintf(path.text, sizeof(path.text), "%s/%s", base, name);
    return path;
}

// Rename onto an existing name replaces it in one step; base is on a writable filesystem.
void CheckRenameIn(const char* base, bool hard_links)
{
    struct stat status;
    struct stat parent_before;
    struct stat parent_after;
    Check(mkdir(base, 0755) == 0, "mkdir for the rename checks");
    Check(Put(Join(base, "old").text, "old") && Put(Join(base, "new").text, "new") &&
              rename(Join(base, "new").text, Join(base, "old").text) == 0 &&
              Holds(Join(base, "old").text, "new"),
          "rename onto a file replaces it");
    errno = 0;
    Check(stat(Join(base, "new").text, &status) == -1 && errno == ENOENT,
          "the renamed name is gone");

    Check(symlink("nowhere", Join(base, "link").text) == 0 && Put(Join(base, "plain").text, "p") &&
              rename(Join(base, "plain").text, Join(base, "link").text) == 0 &&
              lstat(Join(base, "link").text, &status) == 0 && S_ISREG(status.st_mode) &&
              Holds(Join(base, "link").text, "p"),
          "rename onto a symbolic link replaces the link");

    if (hard_links)
    {
        Check(link(Join(base, "old").text, Join(base, "twin").text) == 0 &&
                  rename(Join(base, "old").text, Join(base, "twin").text) == 0 &&
                  stat(Join(base, "old").text, &status) == 0 && status.st_nlink == 2 &&
                  stat(Join(base, "twin").text, &status) == 0 && status.st_nlink == 2 &&
                  unlink(Join(base, "twin").text) == 0,
              "rename onto its own hard link changes nothing");
    }

    Check(mkdir(Join(base, "empty").text, 0755) == 0 && mkdir(Join(base, "full").text, 0755) == 0 &&
              mkdir(Join(base, "full/in").text, 0755) == 0 && Put(Join(base, "file").text, "f"),
          "directories for the rename checks");
    errno = 0;
    Check(rename(Join(base, "file").text, Join(base, "empty").text) == -1 && errno == EISDIR,
          "a file onto a directory");
    errno = 0;
    Check(rename(Join(base, "empty").text, Join(base, "file").text) == -1 && errno == ENOTDIR,
          "a directory onto a file");
    errno = 0;
    Check(rename(Join(base, "empty").text, Join(base, "full").text) == -1 && errno == ENOTEMPTY,
          "a directory onto a non-empty one");
    errno = 0;
    Check(rename(Join(base, "full/in").text, Join(base, "full").text) == -1 && errno == ENOTEMPTY,
          "a directory onto its parent");
    errno = 0;
    Check(rename(Join(base, "full").text, Join(base, "full/in/deeper").text) == -1 &&
              errno == EINVAL,
          "a directory into its own subtree");
    Check(Holds(Join(base, "file").text, "f"), "a refused rename changes nothing");

    Check(mkdir(Join(base, "from").text, 0755) == 0 &&
              mkdir(Join(base, "from/dir").text, 0755) == 0 &&
              mkdir(Join(base, "empty/inner").text, 0755) == 0 &&
              stat(Join(base, "from").text, &parent_before) == 0,
          "directories to move");
    Check(rename(Join(base, "from/dir").text, Join(base, "empty/inner").text) == 0 &&
              stat(Join(base, "from").text, &parent_after) == 0 &&
              stat(Join(base, "empty/inner/..").text, &status) == 0 && S_ISDIR(status.st_mode),
          "a directory onto an empty directory");
    if (hard_links)
    {
        Check(parent_after.st_nlink + 1 == parent_before.st_nlink,
              "the old parent loses the moved directory's link");
    }

    Check(Put(Join(base, "target").text, "t") && Put(Join(base, "source").text, "s"),
          "files for an open target");
    const int target = open(Join(base, "target").text, O_RDONLY);
    Check(target >= 0, "open the target");
    errno = 0;
    Check(rename(Join(base, "source").text, Join(base, "target").text) == -1 && errno == EBUSY,
          "an open target is busy");
    Check(close(target) == 0 && Holds(Join(base, "target").text, "t") &&
              rename(Join(base, "source").text, Join(base, "target").text) == 0 &&
              Holds(Join(base, "target").text, "s"),
          "the target replaces once closed");

    const char* const names[] = {"old",   "link", "file",    "target", "empty/inner",
                                 "empty", "from", "full/in", "full"};
    for (const char* name : names)
    {
        const Named path = Join(base, name);
        Check(lstat(path.text, &status) == 0 &&
                  (S_ISDIR(status.st_mode) ? rmdir(path.text) : unlink(path.text)) == 0,
              "remove a rename check's file");
    }
    Check(rmdir(base) == 0, "remove the rename checks' directory");
}

void CheckRenameNoReplaceIn(const char* base)
{
    struct stat status;
    Check(mkdir(base, 0755) == 0, "mkdir for the no-replace checks");
    Check(Put(Join(base, "a").text, "a") &&
              renameat2(AT_FDCWD, Join(base, "a").text, AT_FDCWD, Join(base, "free").text,
                        RENAME_NOREPLACE) == 0 &&
              Holds(Join(base, "free").text, "a") && stat(Join(base, "a").text, &status) == -1,
          "renameat2 with RENAME_NOREPLACE moves a file to a free name");

    Check(Put(Join(base, "src").text, "s") && Put(Join(base, "file").text, "f") &&
              mkdir(Join(base, "empty").text, 0755) == 0 &&
              symlink("nowhere", Join(base, "dangling").text) == 0,
          "names for the no-replace checks");
    errno = 0;
    Check(renameat2(AT_FDCWD, Join(base, "src").text, AT_FDCWD, Join(base, "file").text,
                    RENAME_NOREPLACE) == -1 &&
              errno == EEXIST && Holds(Join(base, "file").text, "f") &&
              Holds(Join(base, "src").text, "s"),
          "no-replace onto a file is EEXIST");
    errno = 0;
    Check(renameat2(AT_FDCWD, Join(base, "src").text, AT_FDCWD, Join(base, "empty").text,
                    RENAME_NOREPLACE) == -1 &&
              errno == EEXIST && stat(Join(base, "empty").text, &status) == 0 &&
              S_ISDIR(status.st_mode) && Holds(Join(base, "src").text, "s"),
          "no-replace onto an empty folder is EEXIST");
    errno = 0;
    Check(renameat2(AT_FDCWD, Join(base, "src").text, AT_FDCWD, Join(base, "dangling").text,
                    RENAME_NOREPLACE) == -1 &&
              errno == EEXIST && lstat(Join(base, "dangling").text, &status) == 0 &&
              S_ISLNK(status.st_mode) && Holds(Join(base, "src").text, "s"),
          "no-replace onto a dangling link is EEXIST");
    errno = 0;
    Check(renameat2(AT_FDCWD, Join(base, "src").text, AT_FDCWD, Join(base, "file").text, 2) == -1 &&
              errno == EINVAL && Holds(Join(base, "file").text, "f"),
          "an unknown renameat2 flag is EINVAL");
    errno = 0;
    const int descriptor = open("/dev/null", O_RDONLY);
    Check(descriptor >= 0 &&
              renameat2(descriptor, "src", AT_FDCWD, Join(base, "x").text, RENAME_NOREPLACE) ==
                  -1 &&
              errno == ENOTDIR && close(descriptor) == 0,
          "renameat2 with a descriptor that is not a directory");
    Check(renameat(AT_FDCWD, Join(base, "src").text, AT_FDCWD, Join(base, "file").text) == 0 &&
              Holds(Join(base, "file").text, "s") && stat(Join(base, "src").text, &status) == -1,
          "renameat replaces as rename does");

    const char* const names[] = {"free", "file", "empty", "dangling"};
    for (const char* name : names)
    {
        const Named path = Join(base, name);
        Check(lstat(path.text, &status) == 0 &&
                  (S_ISDIR(status.st_mode) ? rmdir(path.text) : unlink(path.text)) == 0,
              "remove a no-replace check's file");
    }
    Check(rmdir(base) == 0, "remove the no-replace checks' directory");
}

constexpr int RaceRounds = 50;

struct RaceSide
{
    const char* base;
    int side;
    int results[RaceRounds];
    int errors[RaceRounds];
};

int race_arrivals[RaceRounds];

void* RaceForNames(void* argument)
{
    auto* side = static_cast<RaceSide*>(argument);
    for (int round = 0; round < RaceRounds; ++round)
    {
        char name[32];
        char text[2] = {static_cast<char>('0' + side->side), '\0'};
        snprintf(name, sizeof(name), "src-%d-%d", side->side, round);
        Put(Join(side->base, name).text, text);
        __atomic_add_fetch(&race_arrivals[round], 1, __ATOMIC_ACQ_REL);
        while (__atomic_load_n(&race_arrivals[round], __ATOMIC_ACQUIRE) < 2)
        {
            sched_yield();
        }
        char final_name[32];
        snprintf(final_name, sizeof(final_name), "race-%d", round);
        errno = 0;
        side->results[round] = renameat2(AT_FDCWD, Join(side->base, name).text, AT_FDCWD,
                                         Join(side->base, final_name).text, RENAME_NOREPLACE);
        side->errors[round] = errno;
    }
    return nullptr;
}

// Two threads rename onto one name each round: one wins, the other gets EEXIST and keeps its file.
void CheckRenameRace(const char* base)
{
    Check(mkdir(base, 0755) == 0, "mkdir for the rename race");
    RaceSide sides[2] = {{base, 0, {}, {}}, {base, 1, {}, {}}};
    memset(race_arrivals, 0, sizeof(race_arrivals));
    pthread_t threads[2];
    Check(pthread_create(&threads[0], nullptr, RaceForNames, &sides[0]) == 0 &&
              pthread_create(&threads[1], nullptr, RaceForNames, &sides[1]) == 0 &&
              pthread_join(threads[0], nullptr) == 0 && pthread_join(threads[1], nullptr) == 0,
          "run the rename race");
    for (int round = 0; round < RaceRounds; ++round)
    {
        const int winner = sides[0].results[round] == 0 ? 0 : 1;
        const int loser = 1 - winner;
        char final_name[32];
        snprintf(final_name, sizeof(final_name), "race-%d", round);
        char winner_name[32];
        char loser_name[32];
        snprintf(winner_name, sizeof(winner_name), "src-%d-%d", winner, round);
        snprintf(loser_name, sizeof(loser_name), "src-%d-%d", loser, round);
        const char winner_text[2] = {static_cast<char>('0' + winner), '\0'};
        const char loser_text[2] = {static_cast<char>('0' + loser), '\0'};
        struct stat status;
        Check(sides[winner].results[round] == 0 && sides[loser].results[round] == -1 &&
                  sides[loser].errors[round] == EEXIST &&
                  Holds(Join(base, final_name).text, winner_text) &&
                  stat(Join(base, winner_name).text, &status) == -1 &&
                  Holds(Join(base, loser_name).text, loser_text) &&
                  unlink(Join(base, final_name).text) == 0 &&
                  unlink(Join(base, loser_name).text) == 0,
              "exactly one renamer wins and the loser keeps its file");
    }
    Check(rmdir(base) == 0, "remove the rename race's directory");
}

void CheckRename()
{
    CheckRenameIn("/home/libc-rename", true);
    CheckRenameIn("/tmp/libc-rename", false);
    CheckRenameNoReplaceIn("/home/libc-rename-n");
    CheckRenameNoReplaceIn("/tmp/libc-rename-n");
    CheckRenameRace("/home/libc-rename-r");
    CheckRenameRace("/tmp/libc-rename-r");
}

bool FileContains(const char* path, const char* text)
{
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return false;
    }
    char contents[1024];
    const size_t length = fread(contents, 1, sizeof(contents) - 1, file);
    fclose(file);
    contents[length] = '\0';
    return strstr(contents, text) != nullptr;
}

// Only numeric output and names /etc/hosts lists, so no name server is asked.
void CheckAddressNames()
{
    sockaddr_in ipv4 = {};
    ipv4.sin_family = AF_INET;
    ipv4.sin_port = htons(8080);
    inet_pton(AF_INET, "10.0.2.15", &ipv4.sin_addr);
    const auto* address = reinterpret_cast<const sockaddr*>(&ipv4);
    char host[NI_MAXHOST];
    char service[NI_MAXSERV];
    Check(getnameinfo(address, sizeof(ipv4), host, sizeof(host), service, sizeof(service),
                      NI_NUMERICHOST | NI_NUMERICSERV) == 0 &&
              strcmp(host, "10.0.2.15") == 0 && strcmp(service, "8080") == 0,
          "getnameinfo numeric IPv4");
    Check(getnameinfo(address, sizeof(ipv4), host, 9, nullptr, 0, NI_NUMERICHOST) == EAI_OVERFLOW &&
              getnameinfo(address, sizeof(ipv4), nullptr, 0, service, 4, 0) == EAI_OVERFLOW,
          "getnameinfo overflow");
    Check(getnameinfo(address, sizeof(ipv4) - 1, host, sizeof(host), nullptr, 0, 0) == EAI_FAMILY &&
              getnameinfo(address, sizeof(ipv4), host, sizeof(host), nullptr, 0, 0x100) ==
                  EAI_BADFLAGS &&
              getnameinfo(address, sizeof(ipv4), nullptr, 0, nullptr, 0, 0) == EAI_NONAME,
          "getnameinfo errors");
    ipv4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Check(getnameinfo(address, sizeof(ipv4), host, sizeof(host), nullptr, 0, NI_NAMEREQD) == 0 &&
              strcmp(host, "localhost") == 0,
          "getnameinfo from /etc/hosts");

    sockaddr_in6 ipv6 = {};
    ipv6.sin6_family = AF_INET6;
    inet_pton(AF_INET6, "fe80::1", &ipv6.sin6_addr);
    address = reinterpret_cast<const sockaddr*>(&ipv6);
    Check(getnameinfo(address, sizeof(ipv6), host, sizeof(host), service, sizeof(service),
                      NI_NUMERICHOST) == 0 &&
              strcmp(host, "fe80::1") == 0 && strcmp(service, "0") == 0,
          "getnameinfo numeric IPv6");
    ipv6.sin6_addr = in6addr_loopback;
    Check(getnameinfo(address, sizeof(ipv6), host, sizeof(host), nullptr, 0, 0) == 0 &&
              strcmp(host, "localhost") == 0,
          "getnameinfo IPv6 from /etc/hosts");
}

void CheckVirtualFiles()
{
    FILE* null_file = fopen("/dev/null", "w");
    Check(null_file != nullptr && fputs("discarded", null_file) >= 0 && fclose(null_file) == 0,
          "writing /dev/null");
    char bytes[16];
    int descriptor = open("/dev/null", O_RDONLY);
    Check(descriptor >= 0 && read(descriptor, bytes, sizeof(bytes)) == 0 && !isatty(descriptor) &&
              close(descriptor) == 0,
          "reading /dev/null ends at once");
    memset(bytes, 0x55, sizeof(bytes));
    descriptor = open("/dev/zero", O_RDONLY);
    Check(descriptor >= 0 && read(descriptor, bytes, sizeof(bytes)) == sizeof(bytes) &&
              bytes[0] == 0 && bytes[15] == 0 && close(descriptor) == 0,
          "reading /dev/zero");
    unsigned char first[16];
    unsigned char second[16];
    descriptor = open("/dev/random", O_RDONLY);
    Check(descriptor >= 0 && read(descriptor, first, sizeof(first)) == sizeof(first) &&
              read(descriptor, second, sizeof(second)) == sizeof(second) &&
              memcmp(first, second, sizeof(first)) != 0 && close(descriptor) == 0,
          "reading /dev/random");
    struct stat status;
    Check(stat("/dev/random", &status) == 0 && S_ISCHR(status.st_mode), "devices are S_IFCHR");

    Check(mkdir("/tmp/libctest", 0755) == 0, "mkdir in /tmp");
    FILE* file = fopen("/tmp/libctest/Data.txt", "w");
    Check(file != nullptr && fprintf(file, "kept in RAM %d\n", 42) > 0 && fclose(file) == 0,
          "writing a /tmp file");
    Check(FileContains("/tmp/libctest/Data.txt", "kept in RAM 42") &&
              access("/tmp/libctest/data.txt", F_OK) != 0,
          "/tmp keeps contents and names are case-sensitive");
    Check(unlink("/tmp/libctest/Data.txt") == 0 && rmdir("/tmp/libctest") == 0,
          "removing from /tmp");

    char expected[32];
    snprintf(expected, sizeof(expected), "Pid:\t%d\n", getpid());
    Check(FileContains("/proc/self/status", "Name:\tlibctest\n") &&
              FileContains("/proc/self/status", expected),
          "/proc/self/status");
    Check(FileContains("/proc/self/maps", " rwx image\n") &&
              FileContains("/proc/self/maps", " rw- stack\n"),
          "/proc/self/maps");
    Check(FileContains("/proc/meminfo", "MemTotal:\t"), "/proc/meminfo");
    snprintf(expected, sizeof(expected), "%d", getpid());
    bool listed = false;
    DIR* processes = opendir("/proc");
    for (const dirent* entry = processes == nullptr ? nullptr : readdir(processes);
         entry != nullptr; entry = readdir(processes))
    {
        listed = listed || (strcmp(entry->d_name, expected) == 0 && entry->d_type == DT_DIR);
    }
    Check(processes != nullptr && closedir(processes) == 0 && listed, "/proc lists the process");
    errno = 0;
    Check(open("/proc/meminfo", O_WRONLY) == -1 && errno == EROFS, "/proc is read-only");
}

long long MonotonicNanoseconds()
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000000LL + now.tv_nsec;
}

void CheckFineClock()
{
    long long previous = MonotonicNanoseconds();
    bool never_back = true;
    for (int reading = 0; reading < 1000; ++reading)
    {
        const long long current = MonotonicNanoseconds();
        never_back = never_back && current >= previous;
        previous = current;
    }
    Check(never_back, "CLOCK_MONOTONIC never decreases");

    // About a millisecond of work: a fraction of a tick, so only a fine clock sees it.
    const long long first = MonotonicNanoseconds();
    volatile unsigned long work = 0;
    for (unsigned long step = 0; step < 20000; ++step)
    {
        work = work + step;
    }
    const long long second = MonotonicNanoseconds();
    Check(second > first && second - first < 10000000, "CLOCK_MONOTONIC is finer than a tick");

    const long long uptime_before = static_cast<long long>(FeatherOS::User::ReadUptime());
    const long long fine_ms = MonotonicNanoseconds() / 1000000;
    const long long uptime_after = static_cast<long long>(FeatherOS::User::ReadUptime());
    Check(fine_ms + 10 > uptime_before && fine_ms < uptime_after + 10,
          "CLOCK_MONOTONIC agrees with the uptime");
}

void CheckZones()
{
    // 2026-03-29 01:00:00 UTC is when Berlin moves to summer time.
    constexpr time_t Spring = 1774746000;
    char text[32];
    struct tm calendar;
    setenv("TZ", "Europe/Berlin", 1);
    tzset();
    const time_t before = Spring - 1;
    Check(localtime_r(&before, &calendar) != nullptr && calendar.tm_hour == 1 &&
              calendar.tm_min == 59 && calendar.tm_isdst == 0 && strcmp(tzname[0], "CET") == 0 &&
              strcmp(tzname[1], "CEST") == 0 && timezone == -3600 && daylight == 1,
          "localtime and tzname in Europe/Berlin");
    Check(localtime_r(&Spring, &calendar) != nullptr && calendar.tm_hour == 3 &&
              calendar.tm_isdst == 1 &&
              strftime(text, sizeof(text), "%H:%M %Z %z", &calendar) == 16 &&
              strcmp(text, "03:00 CEST +0200") == 0,
          "summer time and strftime %Z %z");
    struct tm gap = {};
    gap.tm_year = 126;
    gap.tm_mon = 2;
    gap.tm_mday = 29;
    gap.tm_hour = 2;
    gap.tm_min = 30;
    gap.tm_isdst = -1;
    Check(mktime(&gap) == Spring + 1800 && gap.tm_hour == 3 && gap.tm_isdst == 1,
          "mktime in the skipped hour");
    struct tm repeated = {};
    repeated.tm_year = 126;
    repeated.tm_mon = 9;
    repeated.tm_mday = 25;
    repeated.tm_hour = 2;
    repeated.tm_min = 30;
    repeated.tm_isdst = 0;
    const time_t later = mktime(&repeated);
    repeated.tm_hour = 2;
    repeated.tm_min = 30;
    repeated.tm_isdst = 1;
    Check(later - mktime(&repeated) == 3600, "mktime in the repeated hour follows tm_isdst");
    setenv("TZ", "<+0545>-5:45", 1);
    Check(localtime_r(&Spring, &calendar) != nullptr && calendar.tm_hour == 6 &&
              calendar.tm_min == 45 && strftime(text, sizeof(text), "%Z %z", &calendar) == 11 &&
              strcmp(text, "+0545 +0545") == 0,
          "a POSIX TZ string");
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    Check(localtime_r(&Spring, &calendar) != nullptr && calendar.tm_hour == 21 &&
              calendar.tm_mday == 28 && calendar.tm_isdst == 1,
          "a POSIX TZ string with rules");
    setenv("TZ", "../../etc/passwd", 1);
    Check(localtime_r(&Spring, &calendar) != nullptr && calendar.tm_hour == 1 &&
              strcmp(tzname[0], "UTC") == 0,
          "a TZ naming a path falls back to UTC");
    setenv("TZ", "Asia/Kolkata", 1);
    Check(localtime_r(&Spring, &calendar) != nullptr && calendar.tm_hour == 6 &&
              calendar.tm_min == 30,
          "a zone file of the system");
    unsetenv("TZ");
    tzset();
}

void CheckTime()
{
    const time_t now = time(nullptr);
    Check(now > 1700000000, "time");
    const time_t epoch = 0;
    struct tm calendar;
    Check(gmtime_r(&epoch, &calendar) != nullptr && calendar.tm_year == 70 &&
              calendar.tm_wday == 4 && calendar.tm_yday == 0,
          "gmtime of the epoch");
    Check(strcmp(asctime(&calendar), "Thu Jan  1 00:00:00 1970\n") == 0, "asctime");
    struct tm normalized = {};
    normalized.tm_year = 126;
    normalized.tm_mon = 0;
    normalized.tm_mday = 32;
    normalized.tm_hour = 25;
    Check(mktime(&normalized) == 1769994000 && normalized.tm_mon == 1 && normalized.tm_mday == 2 &&
              normalized.tm_hour == 1 && normalized.tm_wday == 1,
          "mktime normalizes");
    char text[32];
    Check(strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &normalized) == 16 &&
              strcmp(text, "2026-02-02 01:00") == 0,
          "strftime");
    CheckZones();
    struct timespec before;
    struct timespec after;
    const struct timespec pause = {0, 30000000};
    Check(clock_gettime(CLOCK_MONOTONIC, &before) == 0 && nanosleep(&pause, nullptr) == 0 &&
              clock_gettime(CLOCK_MONOTONIC, &after) == 0,
          "nanosleep");
    const long elapsed_ms =
        (after.tv_sec - before.tv_sec) * 1000 + (after.tv_nsec - before.tv_nsec) / 1000000;
    Check(elapsed_ms >= 30, "CLOCK_MONOTONIC measures the sleep");
    const struct timespec brief = {0, 1000000};
    Check(clock_gettime(CLOCK_MONOTONIC, &before) == 0 && nanosleep(&brief, nullptr) == 0 &&
              clock_gettime(CLOCK_MONOTONIC, &after) == 0 &&
              (after.tv_sec - before.tv_sec) * 1000000000L + (after.tv_nsec - before.tv_nsec) >=
                  1000000,
          "a 1 ms nanosleep lasts at least 1 ms");
    CheckFineClock();
    errno = 0;
    const struct timespec invalid = {0, 1000000000};
    Check(nanosleep(&invalid, nullptr) == -1 && errno == EINVAL, "nanosleep rejects bad input");
    struct timespec resolution = {1, 0};
    Check(clock_getres(CLOCK_MONOTONIC, &resolution) == 0 && resolution.tv_sec == 0 &&
              resolution.tv_nsec == 1 && clock_getres(CLOCK_REALTIME, &resolution) == 0 &&
              resolution.tv_nsec == 10000000 && clock_getres(CLOCK_REALTIME, nullptr) == 0,
          "clock_getres");
    errno = 0;
    Check(clock_getres(7, &resolution) == -1 && errno == EINVAL, "clock_getres rejects a clock");
    const time_t before_epoch = -1;
    errno = 0;
    Check(gmtime(&before_epoch) == nullptr && errno == EOVERFLOW, "gmtime before 1970");

    struct timespec real;
    Check(clock_gettime(CLOCK_REALTIME, &real) == 0 && real.tv_sec - time(nullptr) <= 0 &&
              real.tv_sec - time(nullptr) >= -1,
          "CLOCK_REALTIME agrees with time");
    constexpr time_t Hour = 3600;
    struct timespec ahead = {real.tv_sec + Hour, real.tv_nsec};
    struct timespec moved;
    Check(clock_settime(CLOCK_REALTIME, &ahead) == 0 &&
              clock_gettime(CLOCK_REALTIME, &moved) == 0 && moved.tv_sec >= ahead.tv_sec &&
              moved.tv_sec <= ahead.tv_sec + 1,
          "clock_settime moves the clock");
    clock_gettime(CLOCK_REALTIME, &moved);
    moved.tv_sec -= Hour;
    clock_settime(CLOCK_REALTIME, &moved);
    errno = 0;
    Check(clock_settime(CLOCK_MONOTONIC, &real) == -1 && errno == EINVAL,
          "clock_settime sets only CLOCK_REALTIME");
    errno = 0;
    const struct timespec bad_time = {real.tv_sec, 1000000000};
    Check(clock_settime(CLOCK_REALTIME, &bad_time) == -1 && errno == EINVAL,
          "clock_settime rejects bad input");
}

void CheckSpawn()
{
    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("spawned by"),
                              const_cast<char*>("posix_spawn"), nullptr};
    pid_t child = 0;
    int status = -1;
    Check(posix_spawn(&child, "/system/echo", nullptr, nullptr, echo_arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "posix_spawn and waitpid");

    char variable[] = "SPAWNED=yes";
    char* environment[] = {variable, nullptr};
    char* env_arguments[] = {const_cast<char*>("env"), nullptr};
    Check(posix_spawnp(&child, "env", nullptr, nullptr, env_arguments, environment) == 0 &&
              wait(&status) == child && WIFEXITED(status),
          "posix_spawnp with its own environment");

    char* exit_arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("exit7"), nullptr};
    Check(posix_spawn(&child, "libctest", nullptr, nullptr, exit_arguments, environ) == 0 &&
              waitpid(-1, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 7,
          "an exit status through waitpid(-1)");

    char* fault_arguments[] = {const_cast<char*>("hardening"), const_cast<char*>("exec-heap"),
                               nullptr};
    Check(posix_spawn(&child, "hardening", nullptr, nullptr, fault_arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == 11,
          "a CPU exception reports SIGSEGV");

    char* sleep_arguments[] = {const_cast<char*>("sleep"), const_cast<char*>("0.3"), nullptr};
    Check(posix_spawn(&child, "sleep", nullptr, nullptr, sleep_arguments, environ) == 0 &&
              waitpid(child, &status, WNOHANG) == 0 && waitpid(child, &status, 0) == child,
          "WNOHANG while the child runs");

    Check(posix_spawn(&child, "/home/program", nullptr, nullptr, echo_arguments, environ) == ENOENT,
          "posix_spawn of a missing file");
    errno = 0;
    Check(waitpid(-1, &status, 0) == -1 && errno == ECHILD, "waitpid with no children");
}

bool CopyFile(const char* from, const char* to)
{
    FILE* source = fopen(from, "r");
    FILE* target = source == nullptr ? nullptr : fopen(to, "w");
    char buffer[512];
    size_t length = 1;
    while (target != nullptr && length > 0)
    {
        length = fread(buffer, 1, sizeof(buffer), source);
        if (fwrite(buffer, 1, length, target) != length)
        {
            break;
        }
    }
    const bool copied = target != nullptr && length == 0 && !ferror(source);
    if (source != nullptr)
    {
        fclose(source);
    }
    return target != nullptr && fclose(target) == 0 && copied;
}

// 0 once the child exits with status 0, -1 if it fails, or the spawn's error.
int SpawnAndWait(const char* program, bool search)
{
    char* arguments[] = {const_cast<char*>("echo"), const_cast<char*>("spawned from"),
                         const_cast<char*>("the disk"), nullptr};
    pid_t child = 0;
    int status = -1;
    const int error = search ? posix_spawnp(&child, program, nullptr, nullptr, arguments, environ)
                             : posix_spawn(&child, program, nullptr, nullptr, arguments, environ);
    if (error != 0)
    {
        return error;
    }
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0
               ? 0
               : -1;
}

void CheckDiskPrograms()
{
    Check(CopyFile("/system/echo", "/tmp/disk-echo"), "copying a program to /tmp");
    Check(SpawnAndWait("/tmp/disk-echo", false) == 0, "posix_spawn of a program in /tmp");
    char original[PATH_MAX];
    Check(getcwd(original, sizeof(original)) != nullptr && chdir("/tmp") == 0 &&
              SpawnAndWait("./disk-echo", false) == 0 && chdir(original) == 0,
          "posix_spawn of a relative path");
    Check(SpawnAndWait("disk-echo", true) == ENOENT, "posix_spawnp of a program outside PATH");
    Check(setenv("PATH", "::/nowhere:/tmp/", 1) == 0 && SpawnAndWait("disk-echo", true) == 0 &&
              SpawnAndWait("echo", true) == ENOENT && setenv("PATH", "/bin:/sbin:/system", 1) == 0,
          "posix_spawnp searches PATH");
    Check(unsetenv("PATH") == 0 && SpawnAndWait("echo", true) == 0 &&
              setenv("PATH", "/bin:/sbin:/system", 1) == 0,
          "posix_spawnp without PATH");
    Check(SpawnAndWait("/system/hello.txt", false) == ENOEXEC &&
              SpawnAndWait("hello.txt", true) == ENOEXEC,
          "a text file is not a program");
    Check(SpawnAndWait("/dev/zero", false) == ENOEXEC, "a device is not a program");
    Check(SpawnAndWait("/tmp", false) == EISDIR && SpawnAndWait("/tmp/", true) == EISDIR,
          "a directory is not a program");
    Check(SpawnAndWait("/tmp/missing", true) == ENOENT, "posix_spawnp of a missing path");
    Check(unlink("/tmp/disk-echo") == 0, "removing the copied program");
}

void CheckSpawnAttributes()
{
    posix_spawnattr_t attributes;
    short flags = -1;
    pid_t group = -1;
    Check(posix_spawnattr_init(&attributes) == 0 &&
              posix_spawnattr_getflags(&attributes, &flags) == 0 && flags == 0 &&
              posix_spawnattr_getpgroup(&attributes, &group) == 0 && group == 0,
          "posix_spawnattr_init");
    Check(posix_spawnattr_setflags(&attributes, 0x01) == EINVAL &&
              posix_spawnattr_setpgroup(&attributes, -1) == EINVAL,
          "unsupported spawn attributes");

    // A background child does not have the console, so upper's read stops it with SIGTTIN.
    char* upper_arguments[] = {const_cast<char*>("upper"), nullptr};
    pid_t child = 0;
    int status = -1;
    Check(posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND) ==
                  0 &&
              posix_spawn(&child, "upper", nullptr, &attributes, upper_arguments, environ) == 0 &&
              waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status) &&
              WSTOPSIG(status) == SIGTTIN && kill(child, SIGKILL) == 0 &&
              waitpid(child, &status, 0) == child && WIFSIGNALED(status),
          "a new group with POSIX_SPAWN_BACKGROUND is a background job");

    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("session leader"),
                              nullptr};
    Check(posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID) == 0 &&
              posix_spawn(&child, "echo", nullptr, &attributes, echo_arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "POSIX_SPAWN_SETSID");
    Check(posix_spawnattr_destroy(&attributes) == 0, "posix_spawnattr_destroy");
}

// The children SpawnWith's checks start: "libctest probe <what> ..." exits 0 if what it was given
// holds, so the parent learns what the kernel did to the child without reading its mind.
using FeatherOS::User::ProcessCredentials;

bool ReadOwnCredentials(ProcessCredentials* credentials)
{
    return !FeatherOS::User::IsSyscallError(FeatherOS::User::Syscall(
        FeatherOS::User::SyscallNumber::Credentials, reinterpret_cast<uint64_t>(credentials)));
}

unsigned long long Number(const char* text)
{
    return strtoull(text, nullptr, 0);
}

// probe credentials <user> <group> <mask> <rights> <group_count> [groups...]
int ProbeCredentials(int argc, char** argv)
{
    ProcessCredentials own = {};
    if (argc < 8 || !ReadOwnCredentials(&own))
    {
        return 1;
    }
    const unsigned count = static_cast<unsigned>(Number(argv[7]));
    bool matches = own.user == Number(argv[3]) && own.real_user == own.user &&
                   own.saved_user == own.user && own.group == Number(argv[4]) &&
                   own.real_group == own.group && own.saved_group == own.group &&
                   own.file_mask == Number(argv[5]) && own.rights == Number(argv[6]) &&
                   own.group_count == count && argc == 8 + static_cast<int>(count);
    for (unsigned index = 0; matches && index < count; ++index)
    {
        matches = own.groups[index] == Number(argv[8 + index]);
    }
    return matches ? 0 : 1;
}

int Probe(int argc, char** argv)
{
    if (argc == 5 && strcmp(argv[2], "descriptor") == 0)
    {
        const bool open = fcntl(static_cast<int>(Number(argv[3])), F_GETFD) != -1;
        return open == (Number(argv[4]) != 0) ? 0 : 1;
    }
    if (argc == 4 && strcmp(argv[2], "directory") == 0)
    {
        char directory[PATH_MAX];
        return getcwd(directory, sizeof(directory)) != nullptr && strcmp(directory, argv[3]) == 0
                   ? 0
                   : 1;
    }
    if (strcmp(argv[2], "credentials") == 0)
    {
        return ProbeCredentials(argc, argv);
    }
    return 1;
}

// What the parent's own credentials say, as the arguments ProbeCredentials takes.
struct ProbeText
{
    char user[16], group[16], mask[16], rights[24];
};

bool DescribeOwn(ProbeText* text)
{
    ProcessCredentials own = {};
    if (!ReadOwnCredentials(&own))
    {
        return false;
    }
    snprintf(text->user, sizeof(text->user), "%u", own.user);
    snprintf(text->group, sizeof(text->group), "%u", own.group);
    snprintf(text->mask, sizeof(text->mask), "%u", own.file_mask);
    snprintf(text->rights, sizeof(text->rights), "%llu",
             static_cast<unsigned long long>(own.rights));
    return true;
}

// posix_spawn's error, or the child's exit status once it is waited for (-1 if that fails).
int RunProbe(const posix_spawnattr_t* attributes, const posix_spawn_file_actions_t* actions,
             char* const arguments[], int* error)
{
    pid_t child = 0;
    *error = posix_spawn(&child, "libctest", actions, attributes, arguments, environ);
    if (*error != 0)
    {
        return -1;
    }
    int status = -1;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// probe refuse: a child with a few rights and no Identity asks for more, in every way.
int ProbeRefusals()
{
    posix_spawnattr_t attributes;
    char echo[] = "echo";
    char* arguments[] = {echo, nullptr};
    pid_t child = 0;
    int result = 0;

    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightMount);
    result |=
        posix_spawn(&child, "echo", nullptr, &attributes, arguments, environ) == EPERM ? 0 : 1;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightsAll);
    result |=
        posix_spawn(&child, "echo", nullptr, &attributes, arguments, environ) == EPERM ? 0 : 2;
    // Not a right at all.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, 1ULL << 40);
    result |=
        posix_spawn(&child, "echo", nullptr, &attributes, arguments, environ) == EINVAL ? 0 : 4;
    // Another identity needs Identity, which this child was never given.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1001, 100, nullptr, 0, 022);
    result |=
        posix_spawn(&child, "echo", nullptr, &attributes, arguments, environ) == EPERM ? 0 : 8;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 0, 0, nullptr, 0, 022);
    result |=
        posix_spawn(&child, "echo", nullptr, &attributes, arguments, environ) == EPERM ? 0 : 16;
    // Its own identity, with fewer rights and another mask, is allowed.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1000, 100, nullptr, 0, 077);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightSignal);
    char* quiet[] = {
        const_cast<char*>("libctest"), const_cast<char*>("probe"), const_cast<char*>("credentials"),
        const_cast<char*>("1000"),     const_cast<char*>("100"),   const_cast<char*>("63"),
        const_cast<char*>("4"),        const_cast<char*>("0"),     nullptr};
    int error = 0;
    result |= RunProbe(&attributes, nullptr, quiet, &error) == 0 ? 0 : 32;
    // The refusal comes before the program is looked for: a missing one is EPERM too, and only a
    // request that is allowed finds that it is missing.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1001, 100, nullptr, 0, 022);
    result |=
        posix_spawn(&child, "/no/such/program", nullptr, &attributes, arguments, environ) == EPERM
            ? 0
            : 1;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightMount);
    result |=
        posix_spawn(&child, "/no/such/program", nullptr, &attributes, arguments, environ) == EPERM
            ? 0
            : 1;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightSignal);
    result |=
        posix_spawn(&child, "/no/such/program", nullptr, &attributes, arguments, environ) == ENOENT
            ? 0
            : 1;
    // The cap on children cannot be raised without Identity.
    rlimit limits = {17, 17};
    result |= setrlimit(RLIMIT_NPROC, &limits) == -1 && errno == EPERM ? 0 : 64;
    limits = {4, 16};
    result |= setrlimit(RLIMIT_NPROC, &limits) == 0 && getrlimit(RLIMIT_NPROC, &limits) == 0 &&
                      limits.rlim_cur == 4 && limits.rlim_max == 16
                  ? 0
                  : 128;
    return result;
}

// probe plain-child: a child of a real uid other than 0 starts a plain child of its own.
int ProbePlainChild()
{
    char* arguments[] = {
        const_cast<char*>("libctest"), const_cast<char*>("probe"), const_cast<char*>("credentials"),
        const_cast<char*>("1000"),     const_cast<char*>("100"),   const_cast<char*>("18"),
        const_cast<char*>("4"),        const_cast<char*>("0"),     nullptr};
    int error = 0;
    return RunProbe(nullptr, nullptr, arguments, &error) == 0 && error == 0 ? 0 : 1;
}

// Starts and reaps a child of the cap's size, and sees the next one refused.
bool ChildrenUpToCap(unsigned cap)
{
    posix_spawn_file_actions_t quiet;
    posix_spawn_file_actions_init(&quiet);
    posix_spawn_file_actions_addopen(&quiet, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    char echo[] = "echo";
    char* arguments[] = {echo, nullptr};
    pid_t children[FeatherOS::User::MaximumChildLimit + 1];
    bool good = true;
    for (unsigned index = 0; index < cap; ++index)
    {
        good =
            posix_spawn(&children[index], "echo", &quiet, nullptr, arguments, environ) == 0 && good;
    }
    pid_t extra = 0;
    // EAGAIN, not ENOMEM: a full cap is not a lack of memory.
    good = posix_spawn(&extra, "echo", &quiet, nullptr, arguments, environ) == EAGAIN && good;
    // Each child once, in any order.
    for (unsigned index = 0; index < cap; ++index)
    {
        int status = -1;
        const pid_t reaped = waitpid(-1, &status, 0);
        bool known = false;
        for (unsigned other = 0; other < cap; ++other)
        {
            if (children[other] == reaped)
            {
                children[other] = -1;
                known = true;
            }
        }
        good = known && WIFEXITED(status) && WEXITSTATUS(status) == 0 && good;
    }
    errno = 0;
    return good && waitpid(-1, nullptr, 0) == -1 && errno == ECHILD;
}

// probe caps: a child that was given Identity raises its cap, loses Identity to Restrict, and is
// held to 16 at once: the cap it set reads and works as the ceiling it has now.
int ProbeCaps()
{
    rlimit limits = {128, 128};
    if (setrlimit(RLIMIT_NPROC, &limits) != 0 || getrlimit(RLIMIT_NPROC, &limits) != 0 ||
        limits.rlim_cur != 128 || limits.rlim_max != 128)
    {
        return 1;
    }
    if (FeatherOS::User::IsSyscallError(FeatherOS::User::Syscall(
            FeatherOS::User::SyscallNumber::Restrict, FeatherOS::User::RightSignal)))
    {
        return 2;
    }
    if (getrlimit(RLIMIT_NPROC, &limits) != 0 || limits.rlim_cur != 16 || limits.rlim_max != 16)
    {
        return 3;
    }
    return ChildrenUpToCap(16) ? 0 : 4;
}

// What /proc/<pid>/status says of the caller's credentials, one line each as the kernel prints it.
bool StatusHas(const char* uid_line, const char* gid_line)
{
    char path[48];
    char text[1024];
    snprintf(path, sizeof(path), "/proc/%d/status", static_cast<int>(getpid()));
    const int file = open(path, O_RDONLY);
    if (file < 0)
    {
        return false;
    }
    const ssize_t length = read(file, text, sizeof(text) - 1);
    close(file);
    if (length <= 0)
    {
        return false;
    }
    text[length] = '\0';
    return strstr(text, uid_line) != nullptr && strstr(text, gid_line) != nullptr;
}

bool IdsAre(uid_t real, uid_t effective, uid_t saved)
{
    uid_t r = 99, e = 99, s = 99;
    return getresuid(&r, &e, &s) == 0 && r == real && e == effective && s == saved;
}

bool GroupIdsAre(gid_t real, gid_t effective, gid_t saved)
{
    gid_t r = 99, e = 99, s = 99;
    return getresgid(&r, &e, &s) == 0 && r == real && e == effective && s == saved;
}

bool Refused(int result, int error)
{
    return result == -1 && errno == error;
}

// probe ids <scenario>: a child changes its own ids and checks what the getters, the setuid family
// and its status file say. The exit status is the number of the first step that went wrong.
int ProbeIds(const char* scenario)
{
    using FeatherOS::User::RightsAll;
    struct feather_credentials own = {};
    if (strcmp(scenario, "initial") == 0)
    {
        if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0)
        {
            return 1;
        }
        if (getgroups(0, nullptr) != 0 || !IdsAre(0, 0, 0) || !GroupIdsAre(0, 0, 0))
        {
            return 2;
        }
        const char* login = getlogin();
        if (login == nullptr || strcmp(login, "root") != 0 || issetugid() != 0)
        {
            return 3;
        }
        if (feather_credentials(&own) != 0 || own.user != 0 || own.real_user != 0 ||
            own.rights != RightsAll || own.flags != 0 || own.group_count != 0)
        {
            return 4;
        }
        return StatusHas("Uid:\t0\t0\t0\n", "Gid:\t0\t0\t0\n") ? 0 : 5;
    }
    if (strcmp(scenario, "temporary") == 0)
    {
        // The group first: with effective uid 1000 the gids are no longer the process's to change.
        if (setegid(100) != 0 || seteuid(1000) != 0)
        {
            return 1;
        }
        if (getuid() != 0 || geteuid() != 1000)
        {
            return 2;
        }
        if (getgid() != 0 || getegid() != 100)
        {
            return 3;
        }
        if (!IdsAre(0, 1000, 0) || !GroupIdsAre(0, 100, 0))
        {
            return 4;
        }
        if (!StatusHas("Uid:\t0\t1000\t0\n", "Gid:\t0\t100\t0\n"))
        {
            return 5;
        }
        const char* login = getlogin();
        if (login == nullptr || strcmp(login, "root") != 0)
        {
            return 6;
        }
        if (seteuid(0) != 0 || setegid(0) != 0 || geteuid() != 0 || getegid() != 0)
        {
            return 7;
        }
        return IdsAre(0, 0, 0) ? 0 : 8;
    }
    if (strcmp(scenario, "drop") == 0)
    {
        if (setgid(100) != 0 || !GroupIdsAre(100, 100, 100))
        {
            return 1;
        }
        if (setuid(1000) != 0 || !IdsAre(1000, 1000, 1000))
        {
            return 2;
        }
        if (getuid() != 1000 || geteuid() != 1000 || getgid() != 100 || getegid() != 100)
        {
            return 3;
        }
        errno = 0;
        if (getlogin() != nullptr || errno != ENXIO || getgroups(0, nullptr) != 0)
        {
            return 4;
        }
        errno = 0;
        if (!Refused(setuid(0), EPERM) || !Refused(seteuid(0), EPERM) ||
            !Refused(setresuid(0, 0, 0), EPERM))
        {
            return 5;
        }
        errno = 0;
        if (!Refused(setgid(0), EPERM) || !Refused(setresgid(0, 0, 0), EPERM) ||
            !IdsAre(1000, 1000, 1000))
        {
            return 6;
        }
        return StatusHas("Uid:\t1000\t1000\t1000\n", "Gid:\t100\t100\t100\n") ? 0 : 7;
    }
    if (strcmp(scenario, "posix") == 0)
    {
        // Real 1000, effective 1000, saved 0: a user that may still become root.
        if (setresuid(1000, 1000, 0) != 0 || !IdsAre(1000, 1000, 0))
        {
            return 1;
        }
        errno = 0;
        if (!Refused(setuid(2000), EPERM) || !IdsAre(1000, 1000, 0))
        {
            return 2;
        }
        // Unprivileged: setuid changes the effective uid only.
        if (setuid(0) != 0 || !IdsAre(1000, 0, 0))
        {
            return 3;
        }
        // Effective 0: setuid sets all three, and the real uid leaving 0 or not, nothing is left.
        if (setuid(500) != 0 || !IdsAre(500, 500, 500))
        {
            return 4;
        }
        errno = 0;
        return Refused(setuid(0), EPERM) && Refused(seteuid(0), EPERM) ? 0 : 5;
    }
    if (strcmp(scenario, "invalid") == 0)
    {
        errno = 0;
        if (!Refused(setuid(static_cast<uid_t>(-1)), EINVAL) ||
            !Refused(seteuid(static_cast<uid_t>(-1)), EINVAL) ||
            !Refused(setgid(static_cast<gid_t>(-1)), EINVAL) ||
            !Refused(setegid(static_cast<gid_t>(-1)), EINVAL))
        {
            return 1;
        }
        if (setresuid(static_cast<uid_t>(-1), static_cast<uid_t>(-1), static_cast<uid_t>(-1)) !=
                0 ||
            !IdsAre(0, 0, 0))
        {
            return 2;
        }
        gid_t list[4];
        errno = 0;
        if (!Refused(getgroups(1, nullptr), EFAULT) || !Refused(getgroups(-1, list), EINVAL))
        {
            return 3;
        }
        errno = 0;
        return Refused(getresuid(nullptr, nullptr, nullptr), EFAULT) &&
                       Refused(feather_credentials(nullptr), EFAULT)
                   ? 0
                   : 4;
    }
    if (strcmp(scenario, "restrict") == 0)
    {
        const uint64_t kept = FEATHER_RIGHT_SIGNAL | FEATHER_RIGHT_NET_CLIENT;
        if (feather_restrict(kept) != 0 || feather_credentials(&own) != 0 || own.rights != kept)
        {
            return 1;
        }
        // Identity went with the rest: no other user, seteuid(0) brings nothing back, and
        // Restrict only narrows.
        errno = 0;
        if (!Refused(seteuid(1000), EPERM) || seteuid(0) != 0 || feather_restrict(RightsAll) != 0 ||
            feather_credentials(&own) != 0 || own.rights != kept)
        {
            return 2;
        }
        return StatusHas("Rights:\t0x24\n", "Confined:\t0\n") ? 0 : 3;
    }
    return 99;
}

// Each scenario in a child of its own, so this process stays uid 0 with every right.
void CheckUserIds()
{
    Check(getuid() == 0 && geteuid() == 0 && getgid() == 0 && getegid() == 0,
          "getuid, geteuid, getgid and getegid of a shell program");
    uid_t real = 99, effective = 99, saved = 99;
    Check(getresuid(&real, &effective, &saved) == 0 && real == 0 && effective == 0 && saved == 0,
          "getresuid");
    Check(getgroups(0, nullptr) == 0 && issetugid() == 0, "getgroups and issetugid");
    struct feather_credentials credentials = {};
    Check(feather_credentials(&credentials) == 0 && credentials.rights == FEATHER_RIGHTS_ALL &&
              credentials.user == 0 && credentials.flags == 0,
          "feather_credentials of a shell program");
    char libctest[] = "libctest";
    char probe[] = "probe";
    char ids[] = "ids";
    const char* scenarios[] = {"initial", "temporary", "drop", "posix", "invalid", "restrict"};
    for (const char* scenario : scenarios)
    {
        char name[16];
        snprintf(name, sizeof(name), "%s", scenario);
        char* arguments[] = {libctest, probe, ids, name, nullptr};
        int error = 0;
        const int result = RunProbe(nullptr, nullptr, arguments, &error);
        char label[64];
        snprintf(label, sizeof(label), "ids probe %s (step %d)", scenario, result);
        Check(result == 0 && error == 0, label);
    }
}

void CheckSpawnExtras()
{
    ProbeText own;
    Check(DescribeOwn(&own), "the Credentials call");
    char probe[] = "probe";
    char credentials[] = "credentials";
    char libctest[] = "libctest";
    int error = 0;

    // D13: nothing asked, nothing changed.
    char* plain[] = {libctest,  probe,    credentials, own.user,
                     own.group, own.mask, own.rights,  const_cast<char*>("0"),
                     nullptr};
    Check(RunProbe(nullptr, nullptr, plain, &error) == 0 && error == 0,
          "a plain posix_spawn passes on the caller's credentials");

    // An identity and rights, with groups and a mask.
    const gid_t groups[] = {27, 28};
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    Check(posix_spawnattr_setcredentials_np(&attributes, 1000, 100, groups, 2, 077) == 0 &&
              posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightSignal |
                                                            FeatherOS::User::RightNetClient) == 0,
          "credentials and rights attributes");
    char rights_36[] = "36";
    char mask_63[] = "63";
    char user_1000[] = "1000";
    char group_100[] = "100";
    char two[] = "2";
    char g27[] = "27";
    char g28[] = "28";
    char* identity[] = {libctest,  probe, credentials, user_1000, group_100, mask_63,
                        rights_36, two,   g27,         g28,       nullptr};
    Check(RunProbe(&attributes, nullptr, identity, &error) == 0 && error == 0,
          "SpawnWith gives the child an identity, groups, a mask and rights");
    // The caller is what it was.
    ProbeText after;
    Check(DescribeOwn(&after) && strcmp(after.user, own.user) == 0 &&
              strcmp(after.rights, own.rights) == 0,
          "SpawnWith leaves the caller's credentials alone");

    // Only some rights: the caller's identity stays.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightSignal);
    char signal_only[] = "4";
    char* rights_only[] = {libctest,  probe,    credentials, own.user,
                           own.group, own.mask, signal_only, const_cast<char*>("0"),
                           nullptr};
    Check(RunProbe(&attributes, nullptr, rights_only, &error) == 0 && error == 0,
          "SpawnWith with rights only keeps the caller's identity");

    // A child that was given an identity and few rights cannot ask for more, and a plain child of
    // it has no Service or Identity (D14) whatever it was given.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1000, 100, nullptr, 0, 022);
    posix_spawnattr_setrights_np(&attributes,
                                 FeatherOS::User::RightSignal | FeatherOS::User::RightNetClient);
    char* refuse[] = {libctest, const_cast<char*>("probe"), const_cast<char*>("refuse"), nullptr};
    Check(RunProbe(&attributes, nullptr, refuse, &error) == 0 && error == 0,
          "a child with fewer rights is refused more, in every way");
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1000, 100, nullptr, 0, 022);
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightSignal |
                                                  FeatherOS::User::RightService |
                                                  FeatherOS::User::RightIdentity);
    char* plain_child[] = {libctest, probe, const_cast<char*>("plain-child"), nullptr};
    Check(RunProbe(&attributes, nullptr, plain_child, &error) == 0 && error == 0,
          "a real uid other than 0 passes on neither Service nor Identity to a plain child");

    // Refusals leave no child behind: a failed SpawnWith gives its slot back, 20 times over.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, 1ULL << 40);
    char echo[] = "echo";
    char* echo_arguments[] = {echo, nullptr};
    pid_t child = 0;
    errno = 0;
    Check(posix_spawn(&child, "echo", nullptr, &attributes, echo_arguments, environ) == EINVAL &&
              waitpid(-1, nullptr, 0) == -1 && errno == ECHILD,
          "a request with a reserved right leaves no child");
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setdirectory_np(&attributes, "/no/such/directory");
    for (int round = 0; round < 20; ++round)
    {
        if (posix_spawn(&child, "echo", nullptr, &attributes, echo_arguments, environ) != ENOENT)
        {
            Check(false, "a missing working directory refuses the spawn");
        }
    }
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setdirectory_np(&attributes, "/system/echo");
    Check(posix_spawn(&child, "echo", nullptr, &attributes, echo_arguments, environ) == ENOTDIR,
          "a file as the working directory refuses the spawn");
    Check(ChildrenUpToCap(16), "16 children, then the cap, after twenty failed spawns");

    // An identity without rights is a user without Service and Identity: Identity (bit 0) and
    // Service (bit 10) are gone from the other 14 bits.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setcredentials_np(&attributes, 1000, 100, nullptr, 0, 022);
    char without_two[] = "15358";
    char* user_only[] = {libctest,    probe,
                         credentials, user_1000,
                         group_100,   const_cast<char*>("18"),
                         without_two, const_cast<char*>("0"),
                         nullptr};
    Check(RunProbe(&attributes, nullptr, user_only, &error) == 0 && error == 0,
          "an identity asked for without rights gets none of Service and Identity");
    // Asking for them is the way to have them.
    posix_spawnattr_setrights_np(&attributes, FeatherOS::User::RightService |
                                                  FeatherOS::User::RightIdentity |
                                                  FeatherOS::User::RightSignal);
    char asked_three[] = "1029";
    char* user_asked[] = {libctest,    probe,
                          credentials, user_1000,
                          group_100,   const_cast<char*>("18"),
                          asked_three, const_cast<char*>("0"),
                          nullptr};
    Check(RunProbe(&attributes, nullptr, user_asked, &error) == 0 && error == 0,
          "an identity with the rights asked for has them");

    // The cap: lowered below the number of live children it refuses the next, with EAGAIN.
    posix_spawn_file_actions_t quiet_output;
    posix_spawn_file_actions_init(&quiet_output);
    posix_spawn_file_actions_addopen(&quiet_output, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    char sleep_word[] = "sleep";
    char delay[] = "0.3";
    char* sleeper[] = {sleep_word, delay, nullptr};
    pid_t sleepers[3] = {};
    bool started = true;
    for (pid_t& sleeper_id : sleepers)
    {
        started =
            posix_spawn(&sleeper_id, "sleep", &quiet_output, nullptr, sleeper, environ) == 0 &&
            started;
    }
    rlimit lowered = {2, 128};
    pid_t refused_child = 0;
    Check(started && setrlimit(RLIMIT_NPROC, &lowered) == 0 &&
              posix_spawn(&refused_child, "sleep", &quiet_output, nullptr, sleeper, environ) ==
                  EAGAIN,
          "a cap below the live children refuses the next one with EAGAIN");
    int sleeper_status = 0;
    for (const pid_t sleeper_id : sleepers)
    {
        Check(waitpid(sleeper_id, &sleeper_status, 0) == sleeper_id, "reaping the sleepers");
    }
    lowered = {16, 128};
    Check(setrlimit(RLIMIT_NPROC, &lowered) == 0, "the cap back to 16 after the sleepers");
    // Raised, then Identity lost to Restrict: the ceiling of the moment applies.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes,
                                 FeatherOS::User::RightIdentity | FeatherOS::User::RightSignal);
    char* caps_child[] = {libctest, probe, const_cast<char*>("caps"), nullptr};
    Check(RunProbe(&attributes, nullptr, caps_child, &error) == 0 && error == 0,
          "a cap raised with Identity is held to 16 once Identity is gone");

    // The working directory.
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setdirectory_np(&attributes, "/tmp");
    char* directory[] = {libctest, probe, const_cast<char*>("directory"), const_cast<char*>("/tmp"),
                         nullptr};
    Check(RunProbe(&attributes, nullptr, directory, &error) == 0 && error == 0,
          "SpawnWith starts the child in the directory asked for");
    errno = 0;
    char long_path[PATH_MAX + 1];
    memset(long_path, 'a', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = '\0';
    Check(posix_spawnattr_setdirectory_np(&attributes, long_path) == ENAMETOOLONG &&
              posix_spawnattr_setdirectory_np(&attributes, "") == EINVAL &&
              posix_spawnattr_setdescriptors_np(&attributes, -1) == EINVAL &&
              posix_spawnattr_setdescriptors_np(&attributes, 1025) == EINVAL &&
              posix_spawnattr_setcredentials_np(&attributes, 1, 1, groups, 5, 022) == EINVAL &&
              posix_spawnattr_setcredentials_np(&attributes, 1, 1, groups, 2, 01000) == EINVAL &&
              posix_spawnattr_setcredentials_np(&attributes, 0xFFFFFFFF, 1, groups, 2, 022) ==
                  EINVAL,
          "attribute setters refuse what the kernel would");

    // Descriptors below the bound only, close-on-exec ones never.
    const int null_descriptor = open("/dev/null", O_RDONLY);
    Check(null_descriptor >= 0 && dup2(null_descriptor, 10) == 10 &&
              dup2(null_descriptor, 20) == 20 && dup2(null_descriptor, 11) == 11 &&
              fcntl(11, F_SETFD, FD_CLOEXEC) == 0,
          "descriptors 10, 11 (close-on-exec) and 20");
    // Descriptor 3 is surely open, and a socket, a memory object and a pty master cross like a
    // file.
    const bool had_three = fcntl(3, F_GETFD) != -1;
    int pair[2] = {-1, -1};
    const int memory = memfd_create("bound", 0);
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    Check((had_three || dup2(null_descriptor, 3) == 3) && fcntl(3, F_GETFD) != -1 &&
              socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0 && dup2(pair[0], 12) == 12 &&
              memory >= 0 && dup2(memory, 13) == 13 && master >= 0 && dup2(master, 14) == 14,
          "descriptors 3, 12 (a socket), 13 (a memory object) and 14 (a pty master)");
    close(pair[0]);
    close(pair[1]);
    close(memory);
    close(master);
    struct Bound
    {
        int count;
        const char* descriptor;
        const char* expect;
    };
    const Bound bounds[] = {
        {3, "2", "1"},     {3, "3", "0"},   {0, "0", "0"},   {1, "0", "1"},   {1, "1", "0"},
        {10, "10", "0"},   {11, "10", "1"}, {15, "11", "0"}, {15, "20", "0"}, {21, "20", "1"},
        {1024, "20", "1"}, {3, "3", "0"},   {4, "3", "1"},   {12, "12", "0"}, {13, "12", "1"},
        {13, "13", "0"},   {14, "13", "1"}, {14, "14", "0"}, {15, "14", "1"}, {1024, "14", "1"},
    };
    for (const Bound& bound : bounds)
    {
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setdescriptors_np(&attributes, bound.count);
        char* arguments[] = {libctest,
                             probe,
                             const_cast<char*>("descriptor"),
                             const_cast<char*>(bound.descriptor),
                             const_cast<char*>(bound.expect),
                             nullptr};
        Check(RunProbe(&attributes, nullptr, arguments, &error) == 0 && error == 0,
              "SpawnLimitDescriptors inherits exactly the descriptors below the bound");
    }
    close(10);
    close(11);
    close(12);
    close(13);
    close(14);
    close(20);
    if (!had_three)
    {
        close(3);
    }
    if (null_descriptor != 3)
    {
        close(null_descriptor);
    }

    // The cap on children: 16, then 128 for a caller with Identity.
    rlimit limits = {};
    Check(getrlimit(RLIMIT_NPROC, &limits) == 0 && limits.rlim_cur == 16 && limits.rlim_max == 128,
          "the cap on children starts at 16 with a ceiling of 128");
    errno = 0;
    limits = {129, 129};
    Check(setrlimit(RLIMIT_NPROC, &limits) == -1 && errno == EPERM, "129 children are refused");
    errno = 0;
    limits = {5, 4};
    Check(setrlimit(RLIMIT_NPROC, &limits) == -1 && errno == EINVAL, "a cap above its maximum");
    limits = {128, 128};
    Check(setrlimit(RLIMIT_NPROC, &limits) == 0, "raising the cap to 128");
    Check(ChildrenUpToCap(128), "128 tracked children, each waited for once, then the cap");
    limits = {16, 128};
    Check(setrlimit(RLIMIT_NPROC, &limits) == 0, "the cap back to 16");

    // dup2 clears close-on-exec, so a descriptor a file action replaced must get it back.
    const int kept = open("/dev/null", O_RDONLY | O_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    Check(kept >= 0 && (fcntl(kept, F_GETFD) & FD_CLOEXEC) != 0 &&
              posix_spawn_file_actions_addopen(&actions, kept, "/dev/null", O_WRONLY, 0) == 0,
          "a close-on-exec descriptor a file action will replace");
    char* quiet_arguments[] = {libctest,
                               probe,
                               const_cast<char*>("descriptor"),
                               const_cast<char*>("0"),
                               const_cast<char*>("1"),
                               nullptr};
    Check(RunProbe(nullptr, &actions, quiet_arguments, &error) == 0 && error == 0 &&
              (fcntl(kept, F_GETFD) & FD_CLOEXEC) != 0,
          "a replaced descriptor is close-on-exec again afterwards");
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, kept);
    Check(RunProbe(nullptr, &actions, quiet_arguments, &error) == 0 && error == 0 &&
              fcntl(kept, F_GETFD) != -1 && (fcntl(kept, F_GETFD) & FD_CLOEXEC) != 0,
          "a closed descriptor comes back close-on-exec");
    close(kept);
}

pid_t SpawnSleeper(short flags, pid_t group)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, flags);
    posix_spawnattr_setpgroup(&attributes, group);
    char* arguments[] = {const_cast<char*>("sleep"), const_cast<char*>("0.3"), nullptr};
    pid_t child = 0;
    return posix_spawn(&child, "sleep", nullptr, &attributes, arguments, environ) == 0 ? child : -1;
}

// The child CheckSessions starts: in a session of its own, by setsid or by POSIX_SPAWN_SETSID,
// it has no controlling terminal but can still use the console.
int RunSessionChild(bool call_setsid)
{
    if (call_setsid && setsid() != getpid())
    {
        return 1;
    }
    errno = 0;
    const bool no_terminal = getsid(0) == getpid() && getpgrp() == getpid() &&
                             tcgetpgrp(STDIN_FILENO) == -1 && errno == ENOTTY;
    errno = 0;
    const bool no_tty = open("/dev/tty", O_RDWR) == -1 && errno == ENXIO;
    termios settings;
    const bool usable = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &settings) == 0 &&
                        tcsetattr(STDIN_FILENO, TCSANOW, &settings) == 0;
    return no_terminal && no_tty && usable ? 0 : 1;
}

bool SessionChildPasses(const char* mode, short flags)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, flags);
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>(mode), nullptr};
    pid_t child = 0;
    int status = -1;
    return posix_spawn(&child, "libctest", nullptr, &attributes, arguments, environ) == 0 &&
           waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// The shell leads the session, whose controlling terminal is the console.
void CheckSessions()
{
    const pid_t session = getsid(0);
    Check(session > 0 && session != getpid() && getsid(getppid()) == session && getsid(1) == 1,
          "commands run in the shell's session");
    errno = 0;
    Check(getsid(99999) == -1 && errno == ESRCH, "getsid of a missing process");
    errno = 0;
    Check(setsid() == -1 && errno == EPERM, "setsid fails for a group leader");
    const int terminal = open("/dev/tty", O_RDWR);
    const char message[] = "libctest: /dev/tty works\n";
    Check(terminal >= 3 && isatty(terminal) && tcgetpgrp(terminal) == getpgrp() &&
              write(terminal, message, sizeof(message) - 1) ==
                  static_cast<ssize_t>(sizeof(message) - 1) &&
              close(terminal) == 0,
          "/dev/tty opens the controlling terminal");
    Check(SessionChildPasses("session-call", 0), "setsid leaves the controlling terminal behind");
    Check(SessionChildPasses("session-spawned", POSIX_SPAWN_SETSID),
          "POSIX_SPAWN_SETSID cannot take a terminal another session has");
    Check(tcgetpgrp(STDIN_FILENO) == getpgrp(), "new sessions leave the console alone");
}

// The shell starts each command as a group of its own and gives it the console.
void CheckProcessGroups()
{
    const pid_t own = getpgrp();
    Check(own == getpid() && getpgid(0) == own && getpgid(getpid()) == own &&
              tcgetpgrp(STDIN_FILENO) == own,
          "the shell runs a command as its own foreground group");
    errno = 0;
    Check(getpgid(99999) == -1 && errno == ESRCH, "getpgid of a missing process");
    Check(tcsetpgrp(STDIN_FILENO, own) == 0, "the foreground group may move the console");
    errno = 0;
    Check(tcsetpgrp(STDIN_FILENO, 1) == -1 && errno == EPERM,
          "tcsetpgrp to a group of another session");
    const int null_device = open("/dev/null", O_RDONLY);
    errno = 0;
    Check(tcgetpgrp(null_device) == -1 && errno == ENOTTY && close(null_device) == 0,
          "tcgetpgrp needs a terminal");
    char expected[32];
    snprintf(expected, sizeof(expected), "Pgid:\t%d\n", own);
    Check(FileContains("/proc/self/status", expected), "/proc/self/status shows the group");

    const pid_t inherited = SpawnSleeper(0, 0);
    Check(inherited > 0 && getpgid(inherited) == own, "a child joins its parent's group");
    int status = -1;
    Check(waitpid(0, &status, 0) == inherited && WIFEXITED(status), "waitpid(0)");

    const pid_t leader = SpawnSleeper(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND, 0);
    const pid_t member = SpawnSleeper(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND, leader);
    Check(leader > 0 && member > 0 && getpgid(leader) == leader && getpgid(member) == leader,
          "POSIX_SPAWN_SETPGROUP leads or joins a group");
    Check(tcgetpgrp(STDIN_FILENO) == own, "background groups leave the console alone");
    Check(SpawnSleeper(POSIX_SPAWN_SETPGROUP, 1) == -1, "joining an unrelated group fails");
    const pid_t first = waitpid(-leader, &status, 0);
    const pid_t second = waitpid(-leader, &status, 0);
    errno = 0;
    Check(((first == leader && second == member) || (first == member && second == leader)) &&
              waitpid(-leader, &status, WNOHANG) == -1 && errno == ECHILD,
          "waitpid(-group)");
}

volatile sig_atomic_t last_signal = 0;
volatile sig_atomic_t handled_count = 0;
volatile sig_atomic_t nested_signal = 0;

void RecordSignal(int signal_number)
{
    last_signal = signal_number;
    handled_count = handled_count + 1;
}

// A handler that is itself interrupted by another signal's handler.
void RaiseNested(int signal_number)
{
    last_signal = signal_number;
    raise(SIGUSR2);
    nested_signal = last_signal;
}

// Floating-point work inside the handler must not leak into the code it interrupted.
void DisturbFloatingPoint(int)
{
    volatile double noise = 3.0;
    for (int index = 0; index < 10; ++index)
    {
        noise = noise * 1.25 + 0.5;
    }
    handled_count = handled_count + (noise > 0 ? 1 : 0);
}

void CheckSignalSets()
{
    sigset_t set = 0;
    Check(sigemptyset(&set) == 0 && set == 0 && sigaddset(&set, SIGINT) == 0 &&
              sigaddset(&set, SIGTERM) == 0 && sigismember(&set, SIGINT) == 1 &&
              sigismember(&set, SIGHUP) == 0 && sigdelset(&set, SIGINT) == 0 &&
              sigismember(&set, SIGINT) == 0 && sigaddset(&set, 0) == -1 && sigfillset(&set) == 0 &&
              sigismember(&set, SIGKILL) == 1,
          "signal sets");
    Check(strcmp(strsignal(SIGTERM), "Terminated") == 0 &&
              strcmp(strsignal(SIGKILL), "Killed") == 0 &&
              strcmp(strsignal(99), "Unknown signal") == 0,
          "strsignal");
}

void CheckSignalHandlers()
{
    Check(signal(SIGUSR1, RecordSignal) == SIG_DFL && raise(SIGUSR1) == 0 &&
              last_signal == SIGUSR1 && handled_count == 1,
          "a handler runs before raise returns");
    volatile double kept = 1.5 * getpid();
    const double expected = kept;
    Check(signal(SIGUSR2, DisturbFloatingPoint) == SIG_DFL && raise(SIGUSR2) == 0 &&
              handled_count == 2 && kept == expected,
          "a handler keeps the interrupted code's registers");

    sigset_t block = 0;
    sigaddset(&block, SIGUSR1);
    sigset_t previous = 0;
    handled_count = 0;
    Check(sigprocmask(SIG_BLOCK, &block, &previous) == 0 && raise(SIGUSR1) == 0 &&
              handled_count == 0,
          "a blocked signal waits");
    Check(sigprocmask(SIG_SETMASK, &previous, nullptr) == 0 && handled_count == 1,
          "unblocking runs the waiting handler");

    Check(signal(SIGUSR2, RecordSignal) == DisturbFloatingPoint &&
              signal(SIGUSR1, RaiseNested) == RecordSignal && raise(SIGUSR1) == 0 &&
              nested_signal == SIGUSR2,
          "a handler can be interrupted by another signal's handler");

    struct sigaction action = {};
    action.sa_handler = RecordSignal;
    action.sa_flags = SA_RESETHAND;
    struct sigaction now = {};
    handled_count = 0;
    Check(sigaction(SIGUSR1, &action, nullptr) == 0 && raise(SIGUSR1) == 0 && handled_count == 1 &&
              sigaction(SIGUSR1, nullptr, &now) == 0 && now.sa_handler == SIG_DFL,
          "SA_RESETHAND goes back to the default action");
    Check(signal(SIGUSR2, SIG_IGN) == RecordSignal && raise(SIGUSR2) == 0,
          "an ignored signal does nothing");
    signal(SIGUSR2, SIG_DFL);
    errno = 0;
    Check(sigaction(SIGKILL, &action, nullptr) == -1 && errno == EINVAL &&
              signal(SIGSTOP, RecordSignal) == SIG_ERR && signal(SIGSTOP, SIG_IGN) == SIG_ERR,
          "SIGKILL and SIGSTOP cannot be handled");
}

void CheckKill()
{
    errno = 0;
    Check(kill(getpid(), 0) == 0 && kill(99999, SIGTERM) == -1 && errno == ESRCH, "kill");
    errno = 0;
    Check(kill(1, SIGTERM) == -1 && errno == EPERM, "init cannot be signaled");
    errno = 0;
    Check(kill(getpid(), 99) == -1 && errno == EINVAL, "kill with an unknown signal");

    const pid_t sleeper = SpawnSleeper(0, 0);
    int status = -1;
    Check(sleeper > 0 && kill(sleeper, SIGTERM) == 0 && waitpid(sleeper, &status, 0) == sleeper &&
              WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM,
          "SIGTERM ends a child");

    // The writer's reader is gone before it starts, so its first write raises SIGPIPE.
    int ends[2];
    posix_spawn_file_actions_t actions;
    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("nobody reads this"),
                              nullptr};
    pid_t writer = 0;
    Check(pipe2(ends, O_CLOEXEC) == 0 && close(ends[0]) == 0 &&
              posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO) == 0 &&
              posix_spawn(&writer, "echo", &actions, nullptr, echo_arguments, environ) == 0 &&
              close(ends[1]) == 0 && waitpid(writer, &status, 0) == writer && WIFSIGNALED(status) &&
              WTERMSIG(status) == SIGPIPE,
          "SIGPIPE ends a writer without a reader");

    // A child's exit raises SIGCHLD, which interrupts calls that wait.
    signal(SIGCHLD, RecordSignal);
    handled_count = 0;
    const pid_t child = SpawnSleeper(0, 0);
    errno = 0;
    Check(child > 0 && pause() == -1 && errno == EINTR && last_signal == SIGCHLD &&
              waitpid(child, &status, 0) == child,
          "SIGCHLD interrupts pause");
    const pid_t second = SpawnSleeper(0, 0);
    const struct timespec long_sleep = {5, 0};
    struct timespec remaining = {0, 0};
    errno = 0;
    Check(second > 0 && nanosleep(&long_sleep, &remaining) == -1 && errno == EINTR &&
              remaining.tv_sec >= 3 && waitpid(second, &status, 0) == second,
          "a signal cuts nanosleep short");
    signal(SIGCHLD, SIG_DFL);
}

// Each sleeper is a child in this program's group, whose parent, the shell, is in another group of
// the session, so the terminal's stop signals stop it.
void CheckStopAndContinue()
{
    const pid_t child = SpawnSleeper(0, 0);
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/status", child);
    int status = -1;
    Check(child > 0 && kill(child, SIGTSTP) == 0 && waitpid(child, &status, WUNTRACED) == child &&
              WIFSTOPPED(status) && !WIFSIGNALED(status) && WSTOPSIG(status) == SIGTSTP &&
              FileContains(path, "State:\tT (stopped)"),
          "SIGTSTP stops a child, and waitpid reports it");
    const struct timespec pause_time = {0, 400000000};
    nanosleep(&pause_time, nullptr);
    Check(waitpid(child, &status, WNOHANG | WUNTRACED) == 0 &&
              waitpid(child, &status, WNOHANG) == 0,
          "a stopped child stays stopped, reported once");
    Check(kill(child, SIGCONT) == 0 && waitpid(child, &status, WCONTINUED) == child &&
              WIFCONTINUED(status) && !WIFEXITED(status) && !WIFSIGNALED(status),
          "SIGCONT continues it, and waitpid reports that");
    // The stop interrupted its sleep, which starts again for the time that was left.
    Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "a stop does not cut a sleep short");

    const pid_t second = SpawnSleeper(0, 0);
    Check(second > 0 && kill(second, SIGSTOP) == 0 && waitpid(-1, &status, WUNTRACED) == second &&
              WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP && kill(second, SIGTERM) == 0 &&
              nanosleep(&pause_time, nullptr) == 0 && waitpid(second, &status, WNOHANG) == 0 &&
              kill(second, SIGCONT) == 0 && waitpid(second, &status, 0) == second &&
              WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM,
          "a signal sent while stopped waits for SIGCONT");
    const pid_t third = SpawnSleeper(0, 0);
    Check(third > 0 && kill(third, SIGTTOU) == 0 && waitpid(third, &status, WUNTRACED) == third &&
              WSTOPSIG(status) == SIGTTOU && kill(third, SIGKILL) == 0 &&
              waitpid(third, &status, 0) == third && WIFSIGNALED(status) &&
              WTERMSIG(status) == SIGKILL,
          "SIGKILL ends a stopped child");

    // A session leader's group is orphaned: nobody in its session could continue it.
    const pid_t leader = SpawnSleeper(POSIX_SPAWN_SETSID, 0);
    Check(leader > 0 && kill(leader, SIGTSTP) == 0 && kill(leader, SIGTTIN) == 0 &&
              waitpid(leader, &status, WUNTRACED) == leader && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0,
          "the terminal's stop signals leave an orphaned group running");
}

pid_t SpawnBackgroundChild(const char* mode)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND);
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>(mode), nullptr};
    pid_t child = 0;
    return posix_spawn(&child, "libctest", nullptr, &attributes, arguments, environ) == 0 ? child
                                                                                          : -1;
}

// The children CheckBackgroundTerminal starts in a background group.
int RunBackgroundChild(const char* mode)
{
    if (strcmp(mode, "background-read") == 0)
    {
        char byte = 0;
        errno = 0;
        return read(STDIN_FILENO, &byte, 1) == -1 && errno == EIO ? 0 : 1;
    }
    termios settings;
    return tcgetattr(STDIN_FILENO, &settings) == 0 &&
                   tcsetattr(STDIN_FILENO, TCSANOW, &settings) == 0
               ? 0
               : 1;
}

// A background group that reads the console or changes its mode stops, unless it ignores or
// blocks the signal; a change it continues in the foreground goes ahead.
void CheckBackgroundTerminal()
{
    const pid_t own = getpgrp();
    int status = -1;
    signal(SIGTTIN, SIG_IGN);
    const pid_t ignoring = SpawnBackgroundChild("background-read");
    signal(SIGTTIN, SIG_DFL);
    Check(ignoring > 0 && waitpid(ignoring, &status, WUNTRACED) == ignoring && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0,
          "a background read that ignores SIGTTIN fails with EIO");

    const pid_t changer = SpawnBackgroundChild("background-change");
    Check(changer > 0 && waitpid(changer, &status, WUNTRACED) == changer && WIFSTOPPED(status) &&
              WSTOPSIG(status) == SIGTTOU && tcgetpgrp(STDIN_FILENO) == own,
          "SIGTTOU stops a background tcsetattr");
    Check(tcsetpgrp(STDIN_FILENO, changer) == 0 && kill(changer, SIGCONT) == 0 &&
              waitpid(changer, &status, 0) == changer && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0 && tcgetpgrp(STDIN_FILENO) == own,
          "the stopped tcsetattr goes ahead once its job has the terminal");

    sigset_t output_signal;
    sigemptyset(&output_signal);
    sigaddset(&output_signal, SIGTTOU);
    sigprocmask(SIG_BLOCK, &output_signal, nullptr);
    const pid_t blocking = SpawnBackgroundChild("background-change");
    sigprocmask(SIG_UNBLOCK, &output_signal, nullptr);
    Check(blocking > 0 && waitpid(blocking, &status, WUNTRACED) == blocking && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0 && tcgetpgrp(STDIN_FILENO) == own,
          "a background tcsetattr that blocks SIGTTOU goes ahead");
}

unsigned long long OwnCpuMilliseconds()
{
    FILE* file = fopen("/proc/self/status", "r");
    char line[64];
    unsigned long long milliseconds = 0;
    while (file != nullptr && fgets(line, sizeof(line), file) != nullptr)
    {
        sscanf(line, "CpuTimeMs:\t%llu", &milliseconds);
    }
    if (file != nullptr)
    {
        fclose(file);
    }
    return milliseconds;
}

void CheckProcessAccounting()
{
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    Check(cpus >= 1 && sysconf(_SC_NPROCESSORS_CONF) == cpus && sysconf(_SC_PAGESIZE) == 4096 &&
              sysconf(_SC_OPEN_MAX) == 256,
          "sysconf");
    errno = 0;
    Check(sysconf(9999) == -1 && errno == EINVAL, "sysconf with an unknown name");
    Check(FileContains("/proc/self/status", "LastCpu:\t") &&
              FileContains("/proc/self/status", "StartTimeMs:\t") &&
              FileContains("/proc/stat", "Cpu0BusyMs:\t"),
          "/proc reports CPU time");
    // Spinning for 300 ms must show up as CPU time, counted in 10 ms timer ticks.
    const unsigned long long before = OwnCpuMilliseconds();
    timespec start{};
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &start);
    volatile unsigned long long spins = 0;
    do
    {
        spins = spins + 1;
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while ((now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000 < 300);
    Check(OwnCpuMilliseconds() >= before + 150, "CPU time grows while the process runs");
}

// Threads here only compute and touch their own data: the C library is not thread-safe yet.
struct SumTask
{
    unsigned long first;
    unsigned long last;
    unsigned long sum;
    pthread_t self;
};

void* SumRange(void* argument)
{
    auto* task = static_cast<SumTask*>(argument);
    task->self = pthread_self();
    for (unsigned long value = task->first; value <= task->last; ++value)
    {
        task->sum += value;
    }
    return task;
}

int release_threads = 0;

void* WaitForRelease(void*)
{
    while (__atomic_load_n(&release_threads, __ATOMIC_ACQUIRE) == 0)
    {
        sched_yield();
    }
    return nullptr;
}

// Several pages deep, so a thread's stack has to grow on demand.
unsigned long DeepSum(unsigned depth)
{
    volatile char page[4096];
    page[0] = static_cast<char>(depth);
    return depth == 0 ? 0
                      : depth + DeepSum(depth - 1) + static_cast<unsigned long>(page[0] - depth);
}

void* DeepStack(void*)
{
    return reinterpret_cast<void*>(DeepSum(40));
}

__thread int tls_counter = 5;
__thread char tls_zeroed[100];
alignas(64) thread_local char tls_aligned[64];

struct TlsReport
{
    int start;
    bool zeroed;
    bool aligned;
    uintptr_t address;
};

void* ReportThreadLocal(void* argument)
{
    auto* report = static_cast<TlsReport*>(argument);
    report->start = tls_counter;
    report->zeroed = true;
    for (const char byte : tls_zeroed)
    {
        report->zeroed = report->zeroed && byte == 0;
    }
    report->aligned = reinterpret_cast<uintptr_t>(tls_aligned) % 64 == 0;
    report->address = reinterpret_cast<uintptr_t>(&tls_counter);
    // Leaves data behind for the next thread that gets this stack slot.
    tls_counter = 1000;
    memset(tls_zeroed, 'x', sizeof(tls_zeroed));
    return nullptr;
}

// Runs four threads and checks each started from the template with its own copy.
bool ThreadLocalRound()
{
    TlsReport reports[4] = {};
    pthread_t threads[4];
    bool fine = true;
    for (int index = 0; index < 4; ++index)
    {
        fine = pthread_create(&threads[index], nullptr, ReportThreadLocal, &reports[index]) == 0 &&
               fine;
    }
    for (int index = 0; index < 4; ++index)
    {
        fine = pthread_join(threads[index], nullptr) == 0 && fine;
        fine = fine && reports[index].start == 5 && reports[index].zeroed &&
               reports[index].aligned &&
               reports[index].address != reinterpret_cast<uintptr_t>(&tls_counter);
        for (int other = 0; other < index; ++other)
        {
            fine = fine && reports[other].address != reports[index].address;
        }
    }
    return fine;
}

pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;
unsigned long shared_counter = 0;

void* CountUnderMutex(void*)
{
    for (int round = 0; round < 20000; ++round)
    {
        pthread_mutex_lock(&counter_mutex);
        // A plain read and write: without the mutex, increments from other CPUs would be lost.
        shared_counter = shared_counter + 1;
        pthread_mutex_unlock(&counter_mutex);
    }
    return nullptr;
}

void* TryLockFromThread(void* argument)
{
    return reinterpret_cast<void*>(
        static_cast<uintptr_t>(pthread_mutex_trylock(static_cast<pthread_mutex_t*>(argument))));
}

void* UnlockFromThread(void* argument)
{
    return reinterpret_cast<void*>(
        static_cast<uintptr_t>(pthread_mutex_unlock(static_cast<pthread_mutex_t*>(argument))));
}

uintptr_t RunWithMutex(void* (*function)(void*), pthread_mutex_t* mutex)
{
    pthread_t thread = 0;
    void* value = nullptr;
    pthread_create(&thread, nullptr, function, mutex);
    pthread_join(thread, &value);
    return reinterpret_cast<uintptr_t>(value);
}

// A bounded queue that producers fill and consumers drain, each side waiting on a condition.
struct Queue
{
    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    int items[8];
    int count;
    int produced;
    long consumed_sum;
};

constexpr int ItemsPerProducer = 500;

void* Produce(void* argument)
{
    auto* queue = static_cast<Queue*>(argument);
    for (int item = 1; item <= ItemsPerProducer; ++item)
    {
        pthread_mutex_lock(&queue->mutex);
        while (queue->count == 8)
        {
            pthread_cond_wait(&queue->not_full, &queue->mutex);
        }
        queue->items[queue->count++] = item;
        pthread_cond_signal(&queue->not_empty);
        pthread_mutex_unlock(&queue->mutex);
    }
    return nullptr;
}

void* Consume(void* argument)
{
    auto* queue = static_cast<Queue*>(argument);
    for (int taken = 0; taken < ItemsPerProducer; ++taken)
    {
        pthread_mutex_lock(&queue->mutex);
        while (queue->count == 0)
        {
            pthread_cond_wait(&queue->not_empty, &queue->mutex);
        }
        queue->consumed_sum += queue->items[--queue->count];
        pthread_cond_signal(&queue->not_full);
        pthread_mutex_unlock(&queue->mutex);
    }
    return nullptr;
}

struct Gate
{
    pthread_mutex_t mutex;
    pthread_cond_t opened;
    bool open;
    int waiting;
};

void* WaitAtGate(void* argument)
{
    auto* gate = static_cast<Gate*>(argument);
    pthread_mutex_lock(&gate->mutex);
    ++gate->waiting;
    while (!gate->open)
    {
        pthread_cond_wait(&gate->opened, &gate->mutex);
    }
    pthread_mutex_unlock(&gate->mutex);
    return nullptr;
}

pthread_key_t value_key;
int destructor_calls = 0;
int resets_left = 0;

void CountDestructor(void* value)
{
    __atomic_add_fetch(&destructor_calls, 1, __ATOMIC_RELAXED);
    // Setting the value again makes the thread's end run the destructor another round.
    if (__atomic_sub_fetch(&resets_left, 1, __ATOMIC_RELAXED) >= 0)
    {
        pthread_setspecific(value_key, value);
    }
}

void* SetKeyValue(void* value)
{
    const bool unset = pthread_getspecific(value_key) == nullptr;
    pthread_setspecific(value_key, value);
    const bool own = pthread_getspecific(value_key) == value;
    return reinterpret_cast<void*>(static_cast<uintptr_t>(unset && own));
}

void CheckThreadKeys()
{
    Check(pthread_key_create(&value_key, CountDestructor) == 0, "pthread_key_create");
    int marker = 0;
    pthread_setspecific(value_key, &marker);
    pthread_t thread;
    void* result = nullptr;
    pthread_create(&thread, nullptr, SetKeyValue, &destructor_calls);
    pthread_join(thread, &result);
    Check(result != nullptr && pthread_getspecific(value_key) == &marker,
          "each thread has its own key value");
    Check(destructor_calls == 1, "a thread's end calls the key's destructor");
    resets_left = 2;
    pthread_create(&thread, nullptr, SetKeyValue, &destructor_calls);
    pthread_join(thread, nullptr);
    Check(destructor_calls == 4, "destructors run again while they set values");
    Check(pthread_key_delete(value_key) == 0 && pthread_getspecific(value_key) == nullptr &&
              pthread_setspecific(value_key, &marker) == EINVAL &&
              pthread_key_delete(value_key) == EINVAL,
          "pthread_key_delete");
    pthread_key_t keys[PTHREAD_KEYS_MAX];
    int created = 0;
    while (created < PTHREAD_KEYS_MAX && pthread_key_create(&keys[created], nullptr) == 0)
    {
        ++created;
    }
    pthread_key_t extra;
    Check(created == PTHREAD_KEYS_MAX && pthread_key_create(&extra, nullptr) == EAGAIN,
          "PTHREAD_KEYS_MAX keys at most");
    for (int index = 0; index < created; ++index)
    {
        pthread_key_delete(keys[index]);
    }
}

pthread_once_t once_control = PTHREAD_ONCE_INIT;
int once_runs = 0;

void RunOnce()
{
    ++once_runs;
}

void* CallOnce(void*)
{
    pthread_once(&once_control, RunOnce);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(once_runs));
}

int detached_go = 0;
int detached_done = 0;

// Waits for the go-ahead, so the join attempt meets a thread that is still running.
void* FinishDetached(void*)
{
    while (__atomic_load_n(&detached_go, __ATOMIC_ACQUIRE) == 0)
    {
        sched_yield();
    }
    __atomic_store_n(&detached_done, 1, __ATOMIC_RELEASE);
    return nullptr;
}

void CheckSynchronization()
{
    pthread_t threads[8];
    for (pthread_t& thread : threads)
    {
        pthread_create(&thread, nullptr, CountUnderMutex, nullptr);
    }
    for (const pthread_t thread : threads)
    {
        pthread_join(thread, nullptr);
    }
    Check(shared_counter == 8 * 20000, "a mutex keeps a shared counter exact across threads");

    pthread_mutex_t mutex;
    pthread_mutex_init(&mutex, nullptr);
    pthread_mutex_lock(&mutex);
    const uintptr_t busy = RunWithMutex(TryLockFromThread, &mutex);
    pthread_mutex_unlock(&mutex);
    Check(busy == EBUSY && pthread_mutex_trylock(&mutex) == 0 &&
              pthread_mutex_unlock(&mutex) == 0 && pthread_mutex_destroy(&mutex) == 0,
          "pthread_mutex_trylock");

    pthread_mutexattr_t attributes;
    pthread_mutexattr_init(&attributes);
    pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_ERRORCHECK);
    pthread_mutex_init(&mutex, &attributes);
    pthread_mutex_lock(&mutex);
    Check(pthread_mutex_lock(&mutex) == EDEADLK &&
              RunWithMutex(UnlockFromThread, &mutex) == EPERM &&
              pthread_mutex_unlock(&mutex) == 0 && pthread_mutex_unlock(&mutex) == EPERM,
          "an error-checking mutex refuses a relock and a stranger's unlock");
    pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex, &attributes);
    pthread_mutex_lock(&mutex);
    pthread_mutex_lock(&mutex);
    pthread_mutex_unlock(&mutex);
    const uintptr_t still_held = RunWithMutex(TryLockFromThread, &mutex);
    pthread_mutex_unlock(&mutex);
    const uintptr_t released = RunWithMutex(TryLockFromThread, &mutex);
    Check(still_held == EBUSY && released == 0, "a recursive mutex counts its owner's locks");

    Queue queue = {
        PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, {}, 0, 0, 0};
    pthread_t workers[4];
    pthread_create(&workers[0], nullptr, Produce, &queue);
    pthread_create(&workers[1], nullptr, Produce, &queue);
    pthread_create(&workers[2], nullptr, Consume, &queue);
    pthread_create(&workers[3], nullptr, Consume, &queue);
    for (const pthread_t worker : workers)
    {
        pthread_join(worker, nullptr);
    }
    Check(queue.count == 0 &&
              queue.consumed_sum == 2L * ItemsPerProducer * (ItemsPerProducer + 1) / 2,
          "condition variables hand items from producers to consumers");

    Gate gate = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, 0};
    pthread_t waiters[4];
    for (pthread_t& waiter : waiters)
    {
        pthread_create(&waiter, nullptr, WaitAtGate, &gate);
    }
    for (bool all_waiting = false; !all_waiting;)
    {
        pthread_mutex_lock(&gate.mutex);
        all_waiting = gate.waiting == 4;
        pthread_mutex_unlock(&gate.mutex);
        sched_yield();
    }
    pthread_mutex_lock(&gate.mutex);
    gate.open = true;
    pthread_cond_broadcast(&gate.opened);
    pthread_mutex_unlock(&gate.mutex);
    bool released_all = true;
    for (const pthread_t waiter : waiters)
    {
        released_all = pthread_join(waiter, nullptr) == 0 && released_all;
    }
    Check(released_all, "pthread_cond_broadcast wakes every waiter");

    pthread_condattr_t condition_attributes;
    pthread_condattr_init(&condition_attributes);
    pthread_condattr_setclock(&condition_attributes, CLOCK_MONOTONIC);
    pthread_cond_t never;
    pthread_cond_init(&never, &condition_attributes);
    struct timespec start;
    struct timespec deadline;
    struct timespec end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    deadline = start;
    deadline.tv_nsec += 60000000;
    if (deadline.tv_nsec >= 1000000000)
    {
        deadline.tv_nsec -= 1000000000;
        ++deadline.tv_sec;
    }
    pthread_mutex_init(&mutex, nullptr);
    pthread_mutex_lock(&mutex);
    const int timed = pthread_cond_timedwait(&never, &mutex, &deadline);
    clock_gettime(CLOCK_MONOTONIC, &end);
    const long waited =
        (end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000;
    Check(timed == ETIMEDOUT && waited >= 50 && waited < 2000 && pthread_mutex_unlock(&mutex) == 0,
          "pthread_cond_timedwait gives up at its deadline, holding the mutex");

    for (pthread_t& thread : threads)
    {
        pthread_create(&thread, nullptr, CallOnce, nullptr);
    }
    bool once_seen = true;
    for (const pthread_t thread : threads)
    {
        void* value = nullptr;
        once_seen =
            pthread_join(thread, &value) == 0 && value == reinterpret_cast<void*>(1) && once_seen;
    }
    Check(once_runs == 1 && once_seen, "pthread_once runs its routine once, before any return");

    pthread_attr_t detached;
    pthread_attr_init(&detached);
    pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
    pthread_t detached_thread = 0;
    Check(pthread_create(&detached_thread, &detached, FinishDetached, nullptr) == 0 &&
              pthread_join(detached_thread, nullptr) == EINVAL,
          "a detached thread cannot be joined");
    __atomic_store_n(&detached_go, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&detached_done, __ATOMIC_ACQUIRE) == 0)
    {
        sched_yield();
    }
    // Once it has ended, its slot is free again: 15 joinable threads fit beside the main one.
    pthread_t full[15];
    int started = 0;
    __atomic_store_n(&release_threads, 0, __ATOMIC_RELEASE);
    for (int attempt = 0; attempt < 100 && started < 15; ++attempt)
    {
        if (pthread_create(&full[started], nullptr, WaitForRelease, nullptr) == 0)
        {
            ++started;
        }
        else
        {
            sched_yield();
        }
    }
    __atomic_store_n(&release_threads, 1, __ATOMIC_RELEASE);
    for (int index = 0; index < started; ++index)
    {
        pthread_join(full[index], nullptr);
    }
    Check(started == 15, "a detached thread gives its slot back when it ends");
}

int RunChild(const char* mode);

void* ReportErrno(void*)
{
    errno = 0;
    close(-1);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(errno));
}

// Each thread keeps 16 blocks of its own pattern live at once and checks every block before
// freeing it, so a heap shared without a lock would show up as a corrupted pattern.
void* HammerHeap(void* argument)
{
    const auto seed = static_cast<unsigned char>(reinterpret_cast<uintptr_t>(argument));
    unsigned char* blocks[16] = {};
    size_t sizes[16] = {};
    uintptr_t failures = 0;
    for (unsigned round = 0; round < 2000; ++round)
    {
        const unsigned slot = round % 16;
        if (blocks[slot] != nullptr)
        {
            for (size_t index = 0; index < sizes[slot]; ++index)
            {
                failures += blocks[slot][index] != seed ? 1 : 0;
            }
            free(blocks[slot]);
        }
        sizes[slot] = (round * 37 + seed) % 700 + 1;
        blocks[slot] = static_cast<unsigned char*>(malloc(sizes[slot]));
        if (blocks[slot] == nullptr)
        {
            // The test fails here anyway; the other blocks go when the process ends.
            // NOLINTNEXTLINE(clang-analyzer-unix.Malloc)
            return reinterpret_cast<void*>(uintptr_t{1});
        }
        if (round % 5 == 0)
        {
            sizes[slot] += 100;
            blocks[slot] = static_cast<unsigned char*>(realloc(blocks[slot], sizes[slot]));
        }
        memset(blocks[slot], seed, sizes[slot]);
    }
    for (unsigned char* block : blocks)
    {
        free(block);
    }
    return reinterpret_cast<void*>(failures);
}

FILE* shared_lines = nullptr;

void* WriteLines(void* argument)
{
    const auto writer = static_cast<int>(reinterpret_cast<uintptr_t>(argument));
    for (int line = 0; line < 100; ++line)
    {
        fprintf(shared_lines, "writer %d line %d end\n", writer, line);
    }
    return nullptr;
}

int slow_constructions = 0;

struct SlowInit
{
    int value;

    SlowInit() : value(0)
    {
        __atomic_add_fetch(&slow_constructions, 1, __ATOMIC_ACQ_REL);
        for (int pause = 0; pause < 20; ++pause)
        {
            sched_yield();
        }
        value = 42;
    }
};

void* ReadSlowStatic(void*)
{
    static SlowInit object;
    return reinterpret_cast<void*>(static_cast<uintptr_t>(object.value));
}

struct Destroyed
{
    int id;
    pthread_t thread;
};

Destroyed destroyed[8];
int destroyed_count = 0;

struct Tracked
{
    int id;

    explicit Tracked(int number) : id(number) {}

    ~Tracked()
    {
        const int index = __atomic_fetch_add(&destroyed_count, 1, __ATOMIC_ACQ_REL);
        destroyed[index] = {id, pthread_self()};
    }
};

thread_local Tracked first_tracked(1);
thread_local Tracked second_tracked(2);

void* UseTracked(void*)
{
    return reinterpret_cast<void*>(static_cast<uintptr_t>(first_tracked.id + second_tracked.id));
}

void* TryLockStdout(void*)
{
    const int locked = ftrylockfile(stdout);
    if (locked == 0)
    {
        funlockfile(stdout);
    }
    return reinterpret_cast<void*>(static_cast<uintptr_t>(locked == 0 ? 1 : 0));
}

unsigned long ReadOwnPages()
{
    char text[512];
    FILE* status_file = fopen("/proc/self/status", "r");
    const size_t length =
        status_file == nullptr ? 0 : fread(text, 1, sizeof(text) - 1, status_file);
    if (status_file != nullptr)
    {
        fclose(status_file);
    }
    text[length] = '\0';
    const char* pages = strstr(text, "\nPages:\t");
    return pages == nullptr ? 0 : strtoul(pages + 8, nullptr, 10);
}

void CheckMemoryReturns()
{
    const unsigned long before = ReadOwnPages();
    pthread_t deep = 0;
    pthread_create(&deep, nullptr, DeepStack, nullptr);
    pthread_join(deep, nullptr);
    const unsigned long after = ReadOwnPages();
    Check(before > 0 && after <= before, "a joined thread's stack pages go back");

    // This process has threads by now, so the pages the heap returns need a TLB shootdown.
    void* const start = sbrk(0);
    void* block = malloc(512 * 1024);
    const unsigned long grown = ReadOwnPages();
    free(block);
    Check(block != nullptr && grown > after + 100 &&
              static_cast<char*>(sbrk(0)) < static_cast<char*>(start) + 256 * size_t{1024} &&
              ReadOwnPages() < grown - 100,
          "a process with threads still gives heap pages back");
}

void CheckThreadSafeLibrary()
{
    errno = EINTR;
    pthread_t thread = 0;
    void* value = nullptr;
    Check(pthread_create(&thread, nullptr, ReportErrno, nullptr) == 0 &&
              pthread_join(thread, &value) == 0 &&
              value == reinterpret_cast<void*>(static_cast<uintptr_t>(EBADF)) && errno == EINTR,
          "each thread has its own errno");

    pthread_t threads[8];
    for (uintptr_t index = 0; index < 8; ++index)
    {
        pthread_create(&threads[index], nullptr, HammerHeap, reinterpret_cast<void*>(index + 0x40));
    }
    bool heap_intact = true;
    for (const pthread_t worker : threads)
    {
        heap_intact = pthread_join(worker, &value) == 0 && value == nullptr && heap_intact;
    }
    Check(heap_intact, "malloc, realloc and free from many threads at once");

    shared_lines = fopen("/tmp/lines.txt", "w");
    for (uintptr_t index = 0; index < 4; ++index)
    {
        pthread_create(&threads[index], nullptr, WriteLines, reinterpret_cast<void*>(index));
    }
    for (uintptr_t index = 0; index < 4; ++index)
    {
        pthread_join(threads[index], nullptr);
    }
    fclose(shared_lines);
    FILE* lines = fopen("/tmp/lines.txt", "r");
    char text[64];
    int whole = 0;
    int read_count = 0;
    while (lines != nullptr && fgets(text, sizeof(text), lines) != nullptr)
    {
        int writer = -1;
        int line = -1;
        char end[8] = {};
        ++read_count;
        whole += sscanf(text, "writer %d line %d %7s", &writer, &line, end) == 3 &&
                         strcmp(end, "end") == 0 && writer >= 0 && writer < 4
                     ? 1
                     : 0;
    }
    if (lines != nullptr)
    {
        fclose(lines);
    }
    unlink("/tmp/lines.txt");
    Check(read_count == 400 && whole == 400, "each fprintf call's line stays whole");

    for (pthread_t& worker : threads)
    {
        pthread_create(&worker, nullptr, ReadSlowStatic, nullptr);
    }
    bool all_initialized = true;
    for (const pthread_t worker : threads)
    {
        all_initialized = pthread_join(worker, &value) == 0 &&
                          value == reinterpret_cast<void*>(uintptr_t{42}) && all_initialized;
    }
    Check(all_initialized && slow_constructions == 1,
          "a function-local static is built once while other threads wait");

    Check(pthread_create(&thread, nullptr, UseTracked, nullptr) == 0 &&
              pthread_join(thread, &value) == 0 && value == reinterpret_cast<void*>(uintptr_t{3}) &&
              destroyed_count == 2 && destroyed[0].id == 2 && destroyed[1].id == 1 &&
              destroyed[0].thread == thread && destroyed[1].thread == thread,
          "thread_local destructors run in their thread, newest first");

    flockfile(stdout);
    pthread_create(&thread, nullptr, TryLockStdout, nullptr);
    pthread_join(thread, &value);
    const bool excluded = value == nullptr;
    funlockfile(stdout);
    pthread_create(&thread, nullptr, TryLockStdout, nullptr);
    pthread_join(thread, &value);
    Check(excluded && value == reinterpret_cast<void*>(uintptr_t{1}),
          "flockfile keeps other threads off a stream");

    const int status = RunChild("thread-local-exit");
    char order[8] = {};
    const int order_file = open("/tmp/order.txt", O_RDONLY);
    const ssize_t order_length = order_file < 0 ? -1 : read(order_file, order, sizeof(order) - 1);
    if (order_file >= 0)
    {
        close(order_file);
    }
    unlink("/tmp/order.txt");
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 0 && order_length == 2 &&
              strcmp(order, "TA") == 0,
          "exit runs thread_local destructors before atexit handlers");
}

int order_file = -1;

struct WritesAtExit
{
    bool used = false;

    ~WritesAtExit()
    {
        write(order_file, "T", 1);
    }
};

thread_local WritesAtExit writes_at_exit;

void WriteAtexitMark()
{
    write(order_file, "A", 1);
}

int RunThreadLocalExitChild()
{
    order_file = open("/tmp/order.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    atexit(WriteAtexitMark);
    writes_at_exit.used = true;
    exit(0);
}

void CheckThreadLocalStorage()
{
    bool zeroed = true;
    for (const char byte : tls_zeroed)
    {
        zeroed = zeroed && byte == 0;
    }
    Check(tls_counter == 5 && zeroed && reinterpret_cast<uintptr_t>(tls_aligned) % 64 == 0,
          "thread-local variables start from their template");
    tls_counter = 77;
    memset(tls_zeroed, 'm', sizeof(tls_zeroed));
    Check(ThreadLocalRound(), "each thread gets its own thread-local variables");
    Check(tls_counter == 77 && tls_zeroed[99] == 'm',
          "a thread's thread-local changes stay its own");
    Check(ThreadLocalRound(), "a reused stack slot starts from the template again");
    static thread_local int counted = 0;
    ++counted;
    Check(counted == 1, "thread_local in a function");
}

int RunChild(const char* mode)
{
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>(mode), nullptr};
    pid_t child = 0;
    int status = -1;
    if (posix_spawn(&child, "libctest", nullptr, nullptr, arguments, environ) != 0 ||
        waitpid(child, &status, 0) != child)
    {
        return -1;
    }
    return status;
}

pthread_rwlock_t shared_rwlock = PTHREAD_RWLOCK_INITIALIZER;
int rwlock_value = 0;

void* WriteUnderRwlock(void*)
{
    for (int round = 0; round < 2000; ++round)
    {
        pthread_rwlock_wrlock(&shared_rwlock);
        rwlock_value = rwlock_value + 1;
        pthread_rwlock_unlock(&shared_rwlock);
    }
    return nullptr;
}

void CheckClockAndRwlock()
{
    const clock_t first = clock();
    usleep(20000);
    const clock_t second = clock();
    Check(first >= 0 && second - first >= 15000 && second - first < 5000000 &&
              CLOCKS_PER_SEC == 1000000,
          "clock counts microseconds");
    pthread_rwlock_t lock;
    Check(pthread_rwlock_init(&lock, nullptr) == 0 && pthread_rwlock_rdlock(&lock) == 0 &&
              pthread_rwlock_tryrdlock(&lock) == 0 && pthread_rwlock_trywrlock(&lock) == EBUSY &&
              pthread_rwlock_unlock(&lock) == 0 && pthread_rwlock_unlock(&lock) == 0 &&
              pthread_rwlock_unlock(&lock) == EPERM && pthread_rwlock_wrlock(&lock) == 0 &&
              pthread_rwlock_tryrdlock(&lock) == EBUSY && pthread_rwlock_destroy(&lock) == EBUSY &&
              pthread_rwlock_unlock(&lock) == 0 && pthread_rwlock_destroy(&lock) == 0,
          "pthread_rwlock single thread");
    pthread_t threads[3] = {};
    bool fine = true;
    for (pthread_t& thread : threads)
    {
        fine = pthread_create(&thread, nullptr, WriteUnderRwlock, nullptr) == 0 && fine;
    }
    for (pthread_t thread : threads)
    {
        fine = pthread_join(thread, nullptr) == 0 && fine;
    }
    pthread_rwlock_rdlock(&shared_rwlock);
    fine = rwlock_value == 6000 && fine;
    pthread_rwlock_unlock(&shared_rwlock);
    Check(fine, "pthread_rwlock writers do not lose updates");
}

void CheckThreads()
{
    SumTask tasks[4];
    pthread_t threads[4];
    bool created = true;
    for (unsigned long index = 0; index < 4; ++index)
    {
        tasks[index] = {index * 1000 + 1, index * 1000 + 1000, 0, 0};
        created = created && pthread_create(&threads[index], nullptr, SumRange, &tasks[index]) == 0;
    }
    Check(created, "pthread_create");
    bool joined = true;
    for (unsigned long index = 0; index < 4; ++index)
    {
        void* value = nullptr;
        joined = joined && pthread_join(threads[index], &value) == 0 && value == &tasks[index] &&
                 tasks[index].sum == (index * 1000 + 1 + index * 1000 + 1000) * 500;
    }
    Check(joined, "pthread_join returns each thread's value");
    Check(pthread_self() == 1 && pthread_equal(tasks[0].self, threads[0]) != 0 &&
              pthread_equal(tasks[0].self, tasks[1].self) == 0,
          "pthread_self");
    Check(pthread_join(pthread_self(), nullptr) == EDEADLK &&
              pthread_join(threads[0], nullptr) == ESRCH && pthread_join(999, nullptr) == ESRCH,
          "pthread_join refuses itself and unknown threads");

    pthread_t waiting[15];
    int created_count = 0;
    while (created_count < 15 &&
           pthread_create(&waiting[created_count], nullptr, WaitForRelease, nullptr) == 0)
    {
        ++created_count;
    }
    pthread_t extra = 0;
    Check(created_count == 15 && pthread_create(&extra, nullptr, WaitForRelease, nullptr) == EAGAIN,
          "16 threads at most");
    char text[512];
    FILE* status_file = fopen("/proc/self/status", "r");
    const size_t length =
        status_file == nullptr ? 0 : fread(text, 1, sizeof(text) - 1, status_file);
    if (status_file != nullptr)
    {
        fclose(status_file);
    }
    text[length] = '\0';
    Check(strstr(text, "Threads:\t16\n") != nullptr, "/proc counts the threads");
    __atomic_store_n(&release_threads, 1, __ATOMIC_RELEASE);
    bool all_joined = true;
    for (int index = 0; index < created_count; ++index)
    {
        all_joined = pthread_join(waiting[index], nullptr) == 0 && all_joined;
    }
    Check(all_joined, "joined threads free their slots");
    pthread_t deep = 0;
    void* deep_value = nullptr;
    Check(pthread_create(&deep, nullptr, DeepStack, nullptr) == 0 &&
              pthread_join(deep, &deep_value) == 0 &&
              deep_value == reinterpret_cast<void*>(40UL * 41 / 2),
          "a thread's stack grows on demand");

    int status = RunChild("thread-exit");
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 9, "exit in a thread ends the process");
    status = RunChild("thread-fault");
    Check(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV,
          "a fault in a thread ends the process");
    status = RunChild("main-exit");
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 4,
          "the process outlives a main thread that calls pthread_exit");
    status = RunChild("main-exit-last");
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "the last pthread_exit ends the process with status 0");
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("thread-block"), nullptr};
    pid_t child = 0;
    const timespec pause_time = {0, 50000000};
    Check(posix_spawn(&child, "libctest", nullptr, nullptr, arguments, environ) == 0 &&
              nanosleep(&pause_time, nullptr) == 0 && kill(child, SIGTERM) == 0 &&
              waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
              WTERMSIG(status) == SIGTERM,
          "a signal ends a process whose threads are all blocked");
}

void* ExitFromThread(void*)
{
    exit(9);
}

void* FaultInThread(void*)
{
    *static_cast<volatile int*>(nullptr) = 1; // NOLINT(clang-analyzer-core.NullDereference)
    return nullptr;
}

void* ExitAfterMain(void* argument)
{
    const timespec pause_time = {0, 30000000};
    nanosleep(&pause_time, nullptr);
    if (argument != nullptr)
    {
        exit(4);
    }
    return nullptr;
}

void* BlockForever(void*)
{
    for (;;)
    {
        pause();
    }
}

// The children CheckThreads starts.
int RunThreadChild(const char* mode)
{
    pthread_t thread = 0;
    if (strcmp(mode, "thread-exit") == 0 || strcmp(mode, "thread-fault") == 0)
    {
        pthread_create(&thread, nullptr, mode[7] == 'e' ? ExitFromThread : FaultInThread, nullptr);
        pthread_join(thread, nullptr);
        return 1;
    }
    if (strcmp(mode, "thread-block") == 0)
    {
        pthread_create(&thread, nullptr, BlockForever, nullptr);
        pthread_join(thread, nullptr);
        return 1;
    }
    pthread_create(&thread, nullptr, ExitAfterMain,
                   strcmp(mode, "main-exit") == 0 ? reinterpret_cast<void*>(1) : nullptr);
    pthread_exit(nullptr);
}

void CheckTerminalSettings()
{
    termios original;
    Check(tcgetattr(STDIN_FILENO, &original) == 0 && (original.c_lflag & ICANON) != 0 &&
              (original.c_lflag & ECHO) != 0 && (original.c_lflag & ISIG) != 0 &&
              (original.c_iflag & ICRNL) != 0 && original.c_cc[VMIN] == 1 &&
              original.c_cc[VTIME] == 0,
          "tcgetattr reports line input");
    termios raw = original;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 0;
    termios check;
    Check(tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0 && tcgetattr(STDIN_FILENO, &check) == 0 &&
              (check.c_lflag & (ICANON | ECHO | ISIG)) == 0 && (check.c_iflag & ICRNL) == 0 &&
              check.c_cc[VMIN] == 0,
          "tcsetattr switches to raw input");
    char bytes[8];
    Check(read(STDIN_FILENO, bytes, sizeof(bytes)) == 0, "a raw read without a minimum returns");
    raw.c_cc[VTIME] = 2;
    struct timespec before;
    struct timespec after;
    clock_gettime(CLOCK_MONOTONIC, &before);
    const bool timed_read =
        tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0 && read(STDIN_FILENO, bytes, 1) == 0;
    clock_gettime(CLOCK_MONOTONIC, &after);
    const long elapsed_ms =
        (after.tv_sec - before.tv_sec) * 1000 + (after.tv_nsec - before.tv_nsec) / 1000000;
    Check(timed_read && elapsed_ms >= 150 && elapsed_ms < 2000, "a raw read times out");
    Check(tcsetattr(STDIN_FILENO, TCSAFLUSH, &original) == 0 &&
              tcgetattr(STDIN_FILENO, &check) == 0 && (check.c_lflag & ICANON) != 0,
          "tcsetattr restores line input");
    errno = 0;
    Check(tcsetattr(STDIN_FILENO, 99, &original) == -1 && errno == EINVAL,
          "tcsetattr with an unknown action");
    const int file = open("/system/hello.txt", O_RDONLY);
    errno = 0;
    Check(file >= 3 && tcgetattr(file, &check) == -1 && errno == ENOTTY && close(file) == 0,
          "tcgetattr on a file");
    // The child switches to raw input and exits without switching back.
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("raw-exit"), nullptr};
    pid_t child = 0;
    int status = -1;
    Check(posix_spawn(&child, "libctest", nullptr, nullptr, arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0 && tcgetattr(STDIN_FILENO, &check) == 0 &&
              (check.c_lflag & ICANON) != 0,
          "terminal settings reset when their owner exits");
}

volatile sig_atomic_t window_changed = 0;

// The child CheckWindowSize starts with a pty slave as standard input, leading a session whose
// controlling terminal the slave becomes, so its group is the foreground one there.
int RunWindowSizeChild()
{
    signal(SIGWINCH, [](int) { window_changed = 1; });
    if (write(STDIN_FILENO, "ready", 5) != 5)
    {
        return 1;
    }
    for (int tries = 0; window_changed == 0 && tries < 500; ++tries)
    {
        usleep(10000);
    }
    winsize size{};
    return window_changed != 0 && tcgetpgrp(STDIN_FILENO) == getpgrp() &&
                   ioctl(STDIN_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row == 30 &&
                   size.ws_col == 100
               ? 0
               : 1;
}

// Either end sets the size; a change reaches the slave's foreground group as SIGWINCH.
void CheckWindowSize(int master, int slave)
{
    winsize size{.ws_row = 40, .ws_col = 120, .ws_xpixel = 0, .ws_ypixel = 0};
    winsize check{};
    Check(ioctl(slave, TIOCSWINSZ, &size) == 0 && ioctl(master, TIOCGWINSZ, &check) == 0 &&
              check.ws_row == 40 && check.ws_col == 120,
          "TIOCSWINSZ on the slave, TIOCGWINSZ on the master");
    errno = 0;
    Check(ioctl(slave, 99) == -1 && errno == EINVAL, "ioctl with an unknown request");
    const int file = open("/system/hello.txt", O_RDONLY);
    errno = 0;
    Check(file >= 0 && ioctl(file, TIOCSWINSZ, &size) == -1 && errno == ENOTTY && close(file) == 0,
          "TIOCSWINSZ on a file");
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("window-size"), nullptr};
    pid_t child = 0;
    const bool spawned =
        posix_spawn_file_actions_init(&actions) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, slave, STDIN_FILENO) == 0 &&
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID) == 0 &&
        posix_spawn(&child, "libctest", &actions, &attributes, arguments, environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    pollfd entry = {.fd = master, .events = POLLIN, .revents = 0};
    char ready[8] = {};
    const bool child_ready = spawned && poll(&entry, 1, 5000) == 1 &&
                             read(master, ready, sizeof(ready)) == 5 &&
                             memcmp(ready, "ready", 5) == 0;
    size.ws_row = 30;
    size.ws_col = 100;
    int status = -1;
    Check(child_ready && ioctl(master, TIOCSWINSZ, &size) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "TIOCSWINSZ on the master sends SIGWINCH to the slave's foreground group");
}

volatile sig_atomic_t hung_up = 0;

// The child CheckHangUp starts as RunWindowSizeChild's, then waits for its master to close.
int RunHangUpChild()
{
    signal(SIGHUP, [](int) { hung_up = 1; });
    if (write(STDIN_FILENO, "ready", 5) != 5)
    {
        return 1;
    }
    for (int tries = 0; hung_up == 0 && tries < 500; ++tries)
    {
        usleep(10000);
    }
    char byte;
    pollfd entry = {.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
    if (hung_up == 0 || read(STDIN_FILENO, &byte, 1) != 0 || poll(&entry, 1, 0) != 1 ||
        (entry.revents & POLLHUP) == 0)
    {
        return 2;
    }
    errno = 0;
    if (write(STDOUT_FILENO, "late", 4) != -1 || errno != EIO)
    {
        return 3;
    }
    errno = 0;
    return open("/dev/tty", O_RDWR) == -1 && errno == ENXIO ? 0 : 4;
}

// Closing the master hangs up the slave and sends SIGHUP to the session there; closing every
// slave descriptor ends the master's reads.
void CheckHangUp()
{
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    int slave =
        master >= 0 && unlockpt(master) == 0 ? open(ptsname(master), O_RDWR | O_NOCTTY) : -1;
    char bytes[8] = {};
    pollfd entry = {.fd = master, .events = POLLIN, .revents = 0};
    Check(slave >= 0 && write(slave, "bye\n", 4) == 4 && close(slave) == 0 &&
              poll(&entry, 1, 0) == 1 &&
              (entry.revents & (POLLIN | POLLHUP)) == (POLLIN | POLLHUP) &&
              read(master, bytes, sizeof(bytes)) == 4 && read(master, bytes, sizeof(bytes)) == 0,
          "a master reads end of file once its slaves are closed");
    Check(close(master) == 0, "closing the master");

    master = posix_openpt(O_RDWR | O_NOCTTY);
    slave = master >= 0 && unlockpt(master) == 0 ? open(ptsname(master), O_RDWR | O_NOCTTY) : -1;
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("hang-up"), nullptr};
    pid_t child = 0;
    const bool spawned =
        slave >= 0 && posix_spawn_file_actions_init(&actions) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, slave, STDIN_FILENO) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, slave, STDOUT_FILENO) == 0 &&
        posix_spawn_file_actions_addclose(&actions, master) == 0 &&
        posix_spawn_file_actions_addclose(&actions, slave) == 0 &&
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID) == 0 &&
        posix_spawn(&child, "libctest", &actions, &attributes, arguments, environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    entry = {.fd = master, .events = POLLIN, .revents = 0};
    const bool child_ready = spawned && close(slave) == 0 && poll(&entry, 1, 5000) == 1 &&
                             read(master, bytes, sizeof(bytes)) == 5 &&
                             memcmp(bytes, "ready", 5) == 0;
    int status = -1;
    Check(child_ready && close(master) == 0 && waitpid(child, &status, 0) == child &&
              WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "closing the master sends SIGHUP and ends the slave's reads and writes");
}

// A pair from both ends: the master's writes go through the slave's line discipline, and what
// the slave writes is the master's to read. Echo is written before the slave's read returns, so
// non-blocking master reads find it.
void CheckPseudoTerminals()
{
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    char name[16] = {};
    Check(master >= 3 && grantpt(master) == 0 && ptsname_r(master, name, sizeof(name)) == 0 &&
              strncmp(name, "/dev/pts/", 9) == 0 && strcmp(ptsname(master), name) == 0,
          "posix_openpt creates a pair");
    errno = 0;
    Check(open(name, O_RDWR | O_NOCTTY) == -1 && errno == EIO, "a pty slave is locked at first");
    const int slave = unlockpt(master) == 0 ? open(name, O_RDWR | O_NOCTTY) : -1;
    winsize size{};
    Check(slave > master && isatty(slave) && !isatty(master) &&
              ioctl(slave, TIOCGWINSZ, &size) == 0 && size.ws_row == 24 && size.ws_col == 80,
          "the unlocked slave is a terminal");
    Check(fcntl(master, F_SETFL, O_NONBLOCK) == 0, "a pty master can be non-blocking");
    char bytes[32];
    errno = 0;
    Check(read(master, bytes, sizeof(bytes)) == -1 && errno == EAGAIN,
          "an idle master has nothing");
    Check(write(master,
                "hi\x7f"
                "ey\r",
                6) == 6 &&
              read(slave, bytes, sizeof(bytes)) == 4 && memcmp(bytes, "hey\n", 4) == 0,
          "the master's writes are an edited line on the slave");
    Check(read(master, bytes, sizeof(bytes)) == 8 && memcmp(bytes, "hi\b \bey\n", 8) == 0,
          "the slave's echo reaches the master");
    Check(write(slave, "out\n", 4) == 4 && read(master, bytes, sizeof(bytes)) == 4 &&
              memcmp(bytes, "out\n", 4) == 0,
          "the slave's output reaches the master");
    termios raw{};
    const bool raw_read = tcgetattr(slave, &raw) == 0;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 3;
    Check(raw_read && tcsetattr(slave, TCSANOW, &raw) == 0 &&
              write(master,
                    "a\x03"
                    "b",
                    3) == 3 &&
              read(slave, bytes, sizeof(bytes)) == 3 &&
              memcmp(bytes,
                     "a\x03"
                     "b",
                     3) == 0,
          "a raw slave reads the master's bytes as they are");
    CheckWindowSize(master, slave);
    CheckHangUp();
    errno = 0;
    Check(ptsname(STDIN_FILENO) == nullptr && errno == ENOTTY && unlockpt(STDIN_FILENO) == -1,
          "the console is no pty master");
    Check(close(slave) == 0 && close(master) == 0, "closing a pair");
    errno = 0;
    Check(open(name, O_RDWR) == -1 && errno == ENOENT, "a closed pair's slave is gone");
}

void CheckSystemCalls()
{
    void* const failed = reinterpret_cast<void*>(-1);
    char* start = static_cast<char*>(sbrk(0));
    Check(start != failed && sbrk(4096) == start && sbrk(0) == start + 4096, "sbrk grows the heap");
    start[4095] = 'x';
    Check(sbrk(-4096) == start + 4096 && sbrk(0) == start, "sbrk shrinks the heap");
    errno = 0;
    Check(sbrk(INTPTR_MIN) == failed && errno == EINVAL, "sbrk below the heap's start");

    constexpr size_t Large = 1024 * 1024;
    void* block = malloc(Large);
    char* grown = static_cast<char*>(sbrk(0));
    free(block);
    Check(block != nullptr && static_cast<char*>(sbrk(0)) + Large / 2 < grown,
          "free returns memory to the kernel");

    // The program's own sbrk memory above malloc's keeps malloc from lowering the break.
    block = malloc(Large);
    char* own = static_cast<char*>(sbrk(4096));
    free(block);
    own[4095] = 'y';
    Check(block != nullptr && own != failed && sbrk(0) == own + 4096 && own[4095] == 'y',
          "malloc leaves the program's sbrk memory alone");
    Check(sbrk(-4096) == own + 4096, "returning the program's sbrk memory");
    const int cpu = sched_getcpu();
    Check(cpu >= 0 && cpu < 64, "sched_getcpu");
    errno = 0;
    Check(reboot(RB_POWER_OFF) == -1 && errno == EPERM, "reboot is refused to programs");
    errno = 0;
    Check(reboot(0) == -1 && errno == EINVAL, "reboot rejects unknown commands");
    Check(featheros_arguments_page() != nullptr, "featheros_arguments_page");
    char line[8];
    errno = 0;
    Check(featheros_read_line("> ", line, 0) == -1 && errno == EINVAL,
          "featheros_read_line needs room");
}

void CheckDescriptors()
{
    const int copy = dup(STDOUT_FILENO);
    Check(copy > STDERR_FILENO && WriteAll(copy, "libctest: written through dup\n") &&
              close(copy) == 0,
          "dup of the console");
    const int file = open("/tmp/libctest-dup.txt", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    Check(file >= 0 && fcntl(file, F_GETFD) == FD_CLOEXEC && fcntl(file, F_SETFD, 0) == 0 &&
              fcntl(file, F_GETFD) == 0,
          "O_CLOEXEC and F_GETFD/F_SETFD");
    const int saved = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 20);
    Check(saved >= 20 && dup2(file, STDOUT_FILENO) == STDOUT_FILENO &&
              write(STDOUT_FILENO, "into the file", 13) == 13 &&
              dup2(saved, STDOUT_FILENO) == STDOUT_FILENO && close(saved) == 0,
          "dup2 over stdout and back");
    char text[16] = {};
    Check(lseek(file, 0, SEEK_SET) == 0 && read(file, text, sizeof(text)) == 13 &&
              strcmp(text, "into the file") == 0 && close(file) == 0,
          "dup2 shares the file");
    errno = 0;
    Check(dup2(STDOUT_FILENO, -1) == -1 && errno == EBADF && dup(99) == -1 && errno == EBADF,
          "bad descriptors for dup");

    posix_spawn_file_actions_t actions;
    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("into a file"), nullptr};
    pid_t child = 0;
    int status = -1;
    Check(posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/libctest-out.txt",
                                               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
              posix_spawn(&child, "echo", &actions, nullptr, echo_arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) &&
              FileContains("/tmp/libctest-out.txt", "into a file\n"),
          "posix_spawn_file_actions_addopen");
    Check(WriteAll(STDOUT_FILENO, "libctest: stdout is back after posix_spawn\n"),
          "file actions leave the caller's descriptors");

    const int input = open("/tmp/libctest-out.txt", O_RDONLY | O_CLOEXEC);
    char* upper_arguments[] = {const_cast<char*>("upper"), nullptr};
    Check(input >= 0 && posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO) == 0 &&
              posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/libctest-upper.txt",
                                               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
              posix_spawn(&child, "upper", &actions, nullptr, upper_arguments, environ) == 0 &&
              waitpid(child, &status, 0) == child && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0 && close(input) == 0 &&
              FileContains("/tmp/libctest-upper.txt", "INTO A FILE\n"),
          "posix_spawn_file_actions_adddup2 onto stdin");
    Check(posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/tmp/missing", O_RDONLY,
                                               0) == 0 &&
              posix_spawn(&child, "upper", &actions, nullptr, upper_arguments, environ) == ENOENT,
          "a failing file action fails posix_spawn");
    Check(unlink("/tmp/libctest-dup.txt") == 0 && unlink("/tmp/libctest-out.txt") == 0 &&
              unlink("/tmp/libctest-upper.txt") == 0,
          "removing the descriptor test files");
}

void RemoveLimitFiles(int count)
{
    char name[40];
    for (int index = 0; index < count; ++index)
    {
        snprintf(name, sizeof(name), "/tmp/libctest-limit-%d", index);
        unlink(name);
    }
}

int FillDescriptors(int* opened, int count)
{
    for (;;)
    {
        const int copy = dup(STDOUT_FILENO);
        if (copy < 0)
        {
            return count;
        }
        opened[count++] = copy;
    }
}

void CheckDescriptorLimits()
{
    constexpr int Files = 80;
    rlimit limits = {};
    Check(getrlimit(RLIMIT_NOFILE, &limits) == 0 && limits.rlim_cur == 256 &&
              limits.rlim_max == 1024 && sysconf(_SC_OPEN_MAX) == 256,
          "the default descriptor limits");

    int opened[320];
    int count = 0;
    char name[40];
    for (; count < Files; ++count)
    {
        snprintf(name, sizeof(name), "/tmp/libctest-limit-%d", count);
        opened[count] = open(name, O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (opened[count] < 0)
        {
            break;
        }
    }
    Check(count == Files, "80 distinct files open at once");
    errno = 0;
    count = FillDescriptors(opened, count);
    Check(errno == EMFILE && opened[count - 1] == 255, "dup stops at the soft limit");

    limits = {300, 1024};
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0 && sysconf(_SC_OPEN_MAX) == 300,
          "setrlimit raises the soft limit");
    errno = 0;
    count = FillDescriptors(opened, count);
    Check(errno == EMFILE && opened[count - 1] == 299, "dup reaches the new soft limit");
    errno = 0;
    Check(dup2(STDOUT_FILENO, 300) == -1 && errno == EBADF &&
              fcntl(STDOUT_FILENO, F_DUPFD, 300) == -1 && errno == EINVAL,
          "dup2 and F_DUPFD at the soft limit");

    limits = {2000, 2000};
    errno = 0;
    Check(setrlimit(RLIMIT_NOFILE, &limits) == -1 && errno == EPERM, "a hard limit above 1024");
    limits = {RLIM_INFINITY, RLIM_INFINITY};
    errno = 0;
    Check(setrlimit(RLIMIT_NOFILE, &limits) == -1 && errno == EPERM, "an unlimited hard limit");
    limits = {400, 300};
    errno = 0;
    Check(setrlimit(RLIMIT_NOFILE, &limits) == -1 && errno == EINVAL,
          "a soft limit above the hard");
    limits = {};
    Check(getrlimit(RLIMIT_NOFILE, &limits) == 0 && limits.rlim_cur == 300 &&
              limits.rlim_max == 1024,
          "a refused setrlimit changes nothing");
    errno = 0;
    Check(getrlimit(99, &limits) == -1 && errno == EINVAL && getrlimit(8, &limits) == -1 &&
              errno == EINVAL && setrlimit(99, &limits) == -1 && errno == EINVAL,
          "another resource");
    errno = 0;
    Check(getrlimit(RLIMIT_NOFILE, reinterpret_cast<rlimit*>(KernelAddress)) == -1 &&
              errno == EFAULT &&
              setrlimit(RLIMIT_NOFILE, reinterpret_cast<const rlimit*>(KernelAddress)) == -1 &&
              errno == EFAULT,
          "a bad rlimit pointer");

    // Lowering the soft limit closes nothing.
    for (int index = count - 50; index < count; ++index)
    {
        close(opened[index]);
    }
    count -= 50;
    limits = {100, 1024};
    errno = 0;
    char byte = 0;
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0 && dup(STDOUT_FILENO) == -1 && errno == EMFILE &&
              write(opened[count - 1], &byte, 0) == 0 && sysconf(_SC_OPEN_MAX) == 100,
          "no new descriptor above a lowered soft limit, the old ones keep working");
    for (int index = 0; index < count; ++index)
    {
        close(opened[index]);
    }
    RemoveLimitFiles(Files);
    limits = {256, 1024};
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0, "restoring the descriptor limits");
}

void CheckLimitInheritance()
{
    int pipe_ends[2] = {-1, -1};
    rlimit limits = {300, 1024};
    Check(pipe2(pipe_ends, O_CLOEXEC) == 0 && setrlimit(RLIMIT_NOFILE, &limits) == 0 &&
              dup2(pipe_ends[1], 280) == 280,
          "a pipe's write end at descriptor 280");
    pid_t child = 0;
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>("rlimit-child"), nullptr};
    const bool spawned = posix_spawn(&child, "libctest", nullptr, nullptr, arguments, environ) == 0;
    close(pipe_ends[1]);
    close(280);
    char reply[4] = {};
    size_t length = 0;
    ssize_t got = 1;
    while (got > 0 && length < sizeof(reply) - 1)
    {
        got = read(pipe_ends[0], reply + length, sizeof(reply) - 1 - length);
        length += got > 0 ? static_cast<size_t>(got) : 0;
    }
    int status = -1;
    Check(spawned && strcmp(reply, "ok") == 0 && waitpid(child, &status, 0) == child &&
              WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "a child inherits the limits and descriptor 280");
    close(pipe_ends[0]);
    limits = {256, 1024};
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0, "restoring the limits after the child");
}

int RunLimitChild()
{
    rlimit limits = {};
    const bool inherited = getrlimit(RLIMIT_NOFILE, &limits) == 0 && limits.rlim_cur == 300 &&
                           limits.rlim_max == 1024 && fcntl(280, F_GETFD) == 0;
    const char* answer = inherited ? "ok" : "no";
    return write(280, answer, 2) == 2 && inherited ? 0 : 1;
}

void CheckPollLimit()
{
    int pipe_ends[2] = {-1, -1};
    Check(pipe(pipe_ends) == 0 && write(pipe_ends[1], "x", 1) == 1, "a ready pipe");
    pollfd entries[257];
    for (pollfd& entry : entries)
    {
        entry = {pipe_ends[0], POLLIN, 0};
    }
    Check(poll(entries, 65, 0) == 65 && poll(entries, 256, 0) == 256, "poll past 64 entries");
    {
        const timespec none = {0, 0};
        sigset_t blocked;
        sigemptyset(&blocked);
        sigaddset(&blocked, SIGUSR1);
        sigset_t before;
        sigprocmask(SIG_BLOCK, nullptr, &before);
        Check(ppoll(entries, 3, &none, &blocked) == 3 && ppoll(entries, 3, nullptr, nullptr) == 3,
              "ppoll with a ready pipe");
        sigset_t after;
        sigprocmask(SIG_BLOCK, nullptr, &after);
        Check(before == after, "ppoll puts the signal mask back");
        pollfd quiet = {pipe_ends[1], POLLIN, 0};
        const timespec brief = {0, 20000000};
        Check(ppoll(&quiet, 1, &brief, &blocked) == 0, "ppoll times out");
    }
    errno = 0;
    Check(poll(entries, 257, 0) == -1 && errno == EINVAL, "poll above the soft limit");
    rlimit limits = {16, 1024};
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0 && poll(entries, 16, 0) == 16,
          "poll at a lowered limit");
    errno = 0;
    Check(poll(entries, 17, 0) == -1 && errno == EINVAL, "poll above a lowered soft limit");
    limits = {256, 1024};
    Check(setrlimit(RLIMIT_NOFILE, &limits) == 0, "restoring the limits after poll");
    close(pipe_ends[0]);
    close(pipe_ends[1]);
}

// Everything a descriptor yields until its end, up to size - 1 bytes.
size_t ReadToEnd(int descriptor, char* text, size_t size)
{
    size_t length = 0;
    for (ssize_t count = 1; count > 0 && length < size - 1; length += static_cast<size_t>(count))
    {
        count = read(descriptor, text + length, size - 1 - length);
        if (count < 0)
        {
            break;
        }
    }
    text[length] = '\0';
    return length;
}

void CheckPipes()
{
    int ends[2] = {-1, -1};
    Check(pipe(ends) == 0 && ends[0] > STDERR_FILENO && ends[1] == ends[0] + 1, "pipe");
    struct stat status;
    Check(fstat(ends[0], &status) == 0 && S_ISFIFO(status.st_mode) && !isatty(ends[0]),
          "a pipe is S_IFIFO");
    errno = 0;
    Check(lseek(ends[0], 0, SEEK_SET) == -1 && errno == ESPIPE, "pipes cannot seek");
    char text[64];
    Check(write(ends[1], "through a pipe", 14) == 14 && read(ends[0], text, 7) == 7 &&
              memcmp(text, "through", 7) == 0,
          "bytes come out in order");
    Check(close(ends[1]) == 0 && ReadToEnd(ends[0], text, sizeof(text)) == 7 &&
              strcmp(text, " a pipe") == 0 && read(ends[0], text, 1) == 0,
          "the end of a pipe once its writer closes");
    close(ends[0]);

    Check(pipe(ends) == 0 && close(ends[0]) == 0, "closing the read end");
    // SIGPIPE would end the program, so it is ignored to see the error itself.
    const sighandler_t previous_pipe = signal(SIGPIPE, SIG_IGN);
    errno = 0;
    Check(write(ends[1], "lost", 4) == -1 && errno == EPIPE, "EPIPE without a reader");
    signal(SIGPIPE, previous_pipe);
    close(ends[1]);

    Check(pipe2(ends, O_CLOEXEC) == 0 && fcntl(ends[0], F_GETFD) == FD_CLOEXEC &&
              fcntl(ends[1], F_GETFD) == FD_CLOEXEC,
          "pipe2 with O_CLOEXEC");
    posix_spawn_file_actions_t actions;
    char* echo_arguments[] = {const_cast<char*>("echo"), const_cast<char*>("from a child"),
                              nullptr};
    pid_t child = 0;
    int child_status = -1;
    Check(posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO) == 0 &&
              posix_spawn(&child, "echo", &actions, nullptr, echo_arguments, environ) == 0 &&
              close(ends[1]) == 0 && ReadToEnd(ends[0], text, sizeof(text)) == 13 &&
              strcmp(text, "from a child\n") == 0 && waitpid(child, &child_status, 0) == child &&
              close(ends[0]) == 0,
          "reading a child's output through a pipe");

    char* upper_arguments[] = {const_cast<char*>("upper"), nullptr};
    Check(pipe2(ends, O_CLOEXEC) == 0 && posix_spawn_file_actions_init(&actions) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, ends[0], STDIN_FILENO) == 0 &&
              posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/libctest-pipe.txt",
                                               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
              posix_spawn(&child, "upper", &actions, nullptr, upper_arguments, environ) == 0 &&
              close(ends[0]) == 0 && write(ends[1], "piped words\n", 12) == 12 &&
              close(ends[1]) == 0 && waitpid(child, &child_status, 0) == child &&
              WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0 &&
              FileContains("/tmp/libctest-pipe.txt", "PIPED WORDS\n") &&
              unlink("/tmp/libctest-pipe.txt") == 0,
          "writing a child's input through a pipe");
}

bool WaitFor(int descriptor, short events, short* returned)
{
    pollfd entry = {descriptor, events, 0};
    const bool ready = poll(&entry, 1, 5000) == 1;
    *returned = entry.revents;
    return ready;
}

void CheckNonBlockingPipes()
{
    int ends[2] = {-1, -1};
    char text[8];
    errno = 0;
    Check(pipe2(ends, O_NONBLOCK | O_CLOEXEC) == 0 &&
              fcntl(ends[0], F_GETFL) == (O_RDONLY | O_NONBLOCK) &&
              fcntl(ends[1], F_GETFL) == (O_WRONLY | O_NONBLOCK),
          "pipe2 with O_NONBLOCK and F_GETFL");
    Check(read(ends[0], text, sizeof(text)) == -1 && errno == EAGAIN, "EAGAIN from an empty pipe");
    char block[512];
    memset(block, 'b', sizeof(block));
    size_t total = 0;
    ssize_t written = 0;
    while ((written = write(ends[1], block, sizeof(block))) > 0)
    {
        total += static_cast<size_t>(written);
    }
    pollfd full = {ends[1], POLLOUT, 0};
    Check(written == -1 && errno == EAGAIN && total == 4096 && poll(&full, 1, 0) == 0,
          "EAGAIN from a full pipe");
    const int copy = dup(ends[0]);
    Check(copy >= 0 && fcntl(copy, F_SETFL, O_RDONLY) == 0 &&
              (fcntl(ends[0], F_GETFL) & O_NONBLOCK) == 0 && close(copy) == 0,
          "F_SETFL changes the open file dup shares");
    short events = 0;
    Check(fcntl(ends[0], F_SETFL, O_NONBLOCK) == 0 && read(ends[0], block, sizeof(block)) == 512 &&
              WaitFor(ends[1], POLLOUT, &events) && events == POLLOUT,
          "reading makes room");
    close(ends[0]);
    close(ends[1]);
    errno = 0;
    Check(fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) == -1 && errno == EINVAL &&
              (fcntl(STDIN_FILENO, F_GETFL) & O_NONBLOCK) == 0,
          "the console stays blocking");
}

sockaddr_in LoopbackAddress(uint16_t port)
{
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

void CheckNonBlockingSockets()
{
    const int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    sockaddr_in address = LoopbackAddress(0);
    socklen_t length = sizeof(address);
    Check(listener >= 0 && fcntl(listener, F_GETFD) == FD_CLOEXEC &&
              bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
              listen(listener, 2) == 0 &&
              getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0,
          "a non-blocking listener");
    errno = 0;
    Check(accept(listener, nullptr, nullptr) == -1 && errno == EAGAIN,
          "EAGAIN from accept with nothing waiting");

    const int client = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    errno = 0;
    Check(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1 &&
              errno == EINPROGRESS,
          "EINPROGRESS from connect");
    short events = 0;
    int error = -1;
    socklen_t error_length = sizeof(error);
    Check(WaitFor(client, POLLOUT, &events) && events == POLLOUT &&
              getsockopt(client, SOL_SOCKET, SO_ERROR, &error, &error_length) == 0 && error == 0 &&
              error_length == sizeof(int),
          "the connection opens in the background");
    int accepted = -1;
    Check(WaitFor(listener, POLLIN, &events) &&
              (accepted = accept4(listener, nullptr, nullptr, SOCK_NONBLOCK)) >= 0 &&
              (fcntl(accepted, F_GETFL) & O_NONBLOCK) != 0,
          "accept4 with SOCK_NONBLOCK");
    char text[8];
    errno = 0;
    Check(recv(accepted, text, sizeof(text), 0) == -1 && errno == EAGAIN,
          "EAGAIN from recv with nothing arrived");
    Check(send(client, "ping", 4, 0) == 4 && WaitFor(accepted, POLLIN, &events) &&
              recv(accepted, text, sizeof(text), 0) == 4 && memcmp(text, "ping", 4) == 0,
          "data through non-blocking sockets");
    errno = 0;
    Check(fcntl(client, F_SETFL, 0) == 0 && recv(client, text, sizeof(text), MSG_DONTWAIT) == -1 &&
              errno == EAGAIN,
          "MSG_DONTWAIT on a blocking socket");
    timeval timeout = {.tv_sec = 1, .tv_usec = 500000};
    timeval read_back = {};
    socklen_t timeout_length = sizeof(read_back);
    Check(setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
              getsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &read_back, &timeout_length) == 0 &&
              read_back.tv_sec == 1 && read_back.tv_usec == 500000,
          "getsockopt SO_RCVTIMEO");
    close(accepted);
    close(client);
    close(listener);

    // Nothing listens on the port the listener had, so the connection is refused.
    const int refused = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    errno = 0;
    Check(connect(refused, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1 &&
              errno == EINPROGRESS && WaitFor(refused, POLLOUT, &events) &&
              (events & POLLERR) != 0 &&
              getsockopt(refused, SOL_SOCKET, SO_ERROR, &error, &error_length) == 0 &&
              error == ECONNREFUSED,
          "SO_ERROR reports a refused connection");
    close(refused);
}

struct BlockedCall
{
    int descriptor;
    ssize_t result;
    int error;
    bool started;
};

void* ReadBlocked(void* argument)
{
    auto* call = static_cast<BlockedCall*>(argument);
    char byte;
    __atomic_store_n(&call->started, true, __ATOMIC_RELEASE);
    call->result = read(call->descriptor, &byte, 1);
    call->error = errno;
    return nullptr;
}

void* ReceiveBlocked(void* argument)
{
    auto* call = static_cast<BlockedCall*>(argument);
    char byte;
    __atomic_store_n(&call->started, true, __ATOMIC_RELEASE);
    call->result = recvfrom(call->descriptor, &byte, 1, 0, nullptr, nullptr);
    call->error = errno;
    return nullptr;
}

// Closing the only descriptor wakes a thread blocked on it; the call fails with EBADF.
bool CloseEndsBlockedCall(int descriptor, void* (*blocked)(void*))
{
    BlockedCall call = {descriptor, 0, 0, false};
    pthread_t thread;
    if (pthread_create(&thread, nullptr, blocked, &call) != 0)
    {
        return false;
    }
    while (!__atomic_load_n(&call.started, __ATOMIC_ACQUIRE))
    {
        sched_yield();
    }
    const timespec pause_time = {0, 50000000};
    nanosleep(&pause_time, nullptr);
    const bool closed = close(descriptor) == 0;
    pthread_join(thread, nullptr);
    return closed && call.result == -1 && call.error == EBADF;
}

void CheckCloseWakesBlockedCalls()
{
    int ends[2] = {-1, -1};
    const bool made_pipe = pipe(ends) == 0;
    const bool pipe_woken = made_pipe && CloseEndsBlockedCall(ends[0], ReadBlocked);
    if (made_pipe)
    {
        close(ends[1]);
    }
    Check(pipe_woken, "closing a pipe's read end fails a blocked read with EBADF");

    const int udp = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in address = LoopbackAddress(0);
    const bool bound =
        udp >= 0 && bind(udp, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    Check(bound && CloseEndsBlockedCall(udp, ReceiveBlocked),
          "closing a UDP socket fails a blocked recvfrom with EBADF");
}

pthread_mutex_t signal_wakeup_mutex = PTHREAD_MUTEX_INITIALIZER;

void* LockHeldMutex(void*)
{
    pthread_mutex_lock(&signal_wakeup_mutex);
    return nullptr;
}

// The children CheckSignalWakeups starts. Each ends up blocked in the kernel, where nothing but a
// signal or the process ending can wake it.
int RunBlockedChild(const char* mode)
{
    if (strcmp(mode, "block-pipe") == 0)
    {
        int ends[2];
        char byte = 0;
        return pipe(ends) == 0 ? static_cast<int>(read(ends[0], &byte, 1)) : 1;
    }
    if (strcmp(mode, "block-sleep") == 0)
    {
        const timespec long_sleep = {10, 0};
        return nanosleep(&long_sleep, nullptr);
    }
    // The thread blocks on a futex, then main exits and SIGKILLs it from another CPU.
    pthread_t thread = 0;
    pthread_mutex_lock(&signal_wakeup_mutex);
    if (pthread_create(&thread, nullptr, LockHeldMutex, nullptr) != 0)
    {
        return 1;
    }
    for (int yields = 0; yields < 4; ++yields)
    {
        sched_yield();
    }
    return 0;
}

bool ReapsWithin2Seconds(pid_t child)
{
    const timespec millisecond = {0, 1000000};
    for (int poll = 0; poll < 2000; ++poll)
    {
        int status = 0;
        if (waitpid(child, &status, WNOHANG) == child)
        {
            return true;
        }
        nanosleep(&millisecond, nullptr);
    }
    kill(child, SIGKILL);
    waitpid(child, nullptr, 0);
    return false;
}

bool BlockedChildEnds(const char* mode, bool kill_it, int round)
{
    char* arguments[] = {const_cast<char*>("libctest"), const_cast<char*>(mode), nullptr};
    pid_t child = 0;
    if (posix_spawn(&child, "libctest", nullptr, nullptr, arguments, environ) != 0)
    {
        return false;
    }
    if (kill_it)
    {
        for (int yields = 0; yields < round % 8; ++yields)
        {
            sched_yield();
        }
        kill(child, SIGKILL);
    }
    return ReapsWithin2Seconds(child);
}

// SIGKILL at any moment of a blocking call must end the call, however it races the check before
// the block.
void CheckSignalWakeups()
{
    constexpr int Rounds = 16;
    bool pipe_ended = true;
    bool sleep_ended = true;
    bool futex_ended = true;
    for (int round = 0; round < Rounds; ++round)
    {
        pipe_ended = BlockedChildEnds("block-pipe", true, round) && pipe_ended;
        sleep_ended = BlockedChildEnds("block-sleep", true, round) && sleep_ended;
        futex_ended = BlockedChildEnds("block-futex", false, round) && futex_ended;
    }
    Check(pipe_ended, "a SIGKILL ended every child blocked in a pipe read");
    Check(sleep_ended, "a SIGKILL ended every child blocked in a sleep");
    Check(futex_ended, "a SIGKILL ended every child blocked in a futex wait");
}

void CheckScanning()
{
    int count = 0;
    char fruit[16];
    Check(sscanf("7 apples", "%d %15s", &count, fruit) == 2 && count == 7 &&
              strcmp(fruit, "apples") == 0,
          "sscanf");
    FILE* file = fopen("/home/LIBCSCAN.TXT", "w+");
    Check(file != nullptr && fprintf(file, "width=%d height=%d\n", 640, 480) > 0, "fprintf");
    rewind(file);
    int width = 0;
    int height = 0;
    Check(fscanf(file, "width=%d height=%d", &width, &height) == 2 && width == 640 && height == 480,
          "fscanf");
    Check(fclose(file) == 0 && remove("/home/LIBCSCAN.TXT") == 0, "removing the scan file");
}

bool Formats(const char* expected, const char* format, ...) __attribute__((format(printf, 2, 3)));

bool Formats(const char* expected, const char* format, ...)
{
    char text[128];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (strcmp(text, expected) != 0)
    {
        printf("libctest: \"%s\" gave \"%s\", expected \"%s\"\n", format, text, expected);
        return false;
    }
    return true;
}

bool Near(double value, double expected, double tolerance)
{
    return fabs(value - expected) <= tolerance;
}

// GCC divides 128-bit integers through the C library's __udivti3 and its relatives.
void CheckWideIntegers()
{
    const unsigned __int128 big =
        static_cast<unsigned __int128>(0x0123456789ABCDEFULL) << 64 | 0xFEDCBA9876543210ULL;
    volatile unsigned __int128 divisor = static_cast<unsigned __int128>(1) << 64 | 3;
    const unsigned __int128 quotient = big / divisor;
    const unsigned __int128 remainder = big % divisor;
    Check(quotient * divisor + remainder == big && remainder < divisor &&
              quotient == 0x0123456789ABCDEFULL,
          "128-bit unsigned division");
    volatile __int128 negative = -static_cast<__int128>(big);
    Check(negative / 7 == -static_cast<__int128>(big / 7) &&
              negative % 7 == -static_cast<__int128>(big % 7),
          "128-bit signed division truncates");
}

#if defined(__x86_64__)
bool NearLong(long double value, long double expected, long double tolerance)
{
    return fabsl(value - expected) <= tolerance;
}

void CheckLongDouble()
{
    Check(floorl(-2.5L) == -3 && ceill(-2.5L) == -2 && truncl(-2.5L) == -2 && roundl(-2.5L) == -3 &&
              rintl(2.5L) == 2 && nearbyintl(3.5L) == 4,
          "long double rounding");
    Check(fmodl(10.0L, 3.0L) == 1 && remainderl(10.0L, 3.0L) == 1 && remainderl(11.0L, 3.0L) == -1,
          "fmodl and remainderl");
    Check(fmodl(0x1p16000L, 3.0L) == 1 && sqrtl(2.0L) * sqrtl(2.0L) - 2 < 1e-18L,
          "fmodl of a large value, sqrtl");
    // The product 1 - 2^-80 rounds to 1, so only a single rounding keeps the -2^-80.
    Check(fmal(1 + 0x1p-40L, 1 - 0x1p-40L, -1.0L) == -0x1p-80L &&
              fmal(0x1p-16382L, 0x1p-60L, 0x1p-16440L) == 0x1p-16440L + 0x1p-16442L &&
              fmal(3.0L, 5.0L, -15.0L) == 0,
          "fmal");
    constexpr long double E = 2.718281828459045235360287471352662498L;
    Check(NearLong(expl(1.0L), E, 1e-18L) && NearLong(logl(E), 1, 1e-18L) && exp2l(10.0L) == 1024 &&
              log2l(1024.0L) == 10 && NearLong(log10l(1000.0L), 3, 1e-18L),
          "expl, exp2l and the logarithms");
    Check(NearLong(expl(-11000.0L) * expl(11000.0L), 1, 1e-14L), "expl of large arguments");
    constexpr long double Pi = 3.141592653589793238462643383279502884L;
    Check(NearLong(sinl(Pi / 6), 0.5L, 1e-18L) && NearLong(cosl(Pi / 3), 0.5L, 1e-18L),
          "sinl and cosl");
    const long double sine = sinl(1000.0L);
    const long double cosine = cosl(1000.0L);
    Check(NearLong(sine * sine + cosine * cosine, 1, 4e-19L) &&
              NearLong(sine, 0.8268795405L, 1e-10L),
          "sinl and cosl of 1000");
    Check(signbit(sinl(-0.0L)) && cosl(-0.0L) == 1 && NearLong(sinl(Pi), 0, 1e-19L),
          "sinl and cosl at zero and pi");
    errno = 0;
    Check(isnan(sqrtl(-1.0L)) && errno == EDOM, "sqrtl of a negative number");
    errno = 0;
    Check(isinf(logl(0.0L)) && errno == ERANGE, "logl of zero");
    errno = 0;
    Check(isinf(expl(20000.0L)) && errno == ERANGE, "expl overflow");
    Check(NearLong(atan2l(1.0L, 1.0L), Pi / 4, 1e-14L) && NearLong(atanl(1.0L), Pi / 4, 1e-14L) &&
              NearLong(powl(2.0L, 0.5L), 1.41421356237309505L, 1e-14L) &&
              NearLong(hypotl(3.0L, 4.0L), 5.0L, 1e-14L) && NearLong(tanhl(0.0L), 0.0L, 1e-14L) &&
              fmaxl(1.0L, 2.0L) == 2.0L && fminl(1.0L, 2.0L) == 1.0L && fminl(NAN, 3.0L) == 3.0L,
          "long double wrappers of double functions, fminl, fmaxl");
}
#endif

void CheckFloatingPoint()
{
    Check(Formats("3.141593 3.142e+00 3.14159 0x1.921fb54442d18p+1", "%f %.3e %g %a", M_PI, M_PI,
                  M_PI, M_PI),
          "printf of pi");
    Check(Formats("[  -0.500] [1e+100] [0.0001] [1e-05] [  inf] [nan]",
                  "[%8.3f] [%g] [%g] [%g] [%5f] [%f]", -0.5, 1e100, 1e-4, 1e-5, HUGE_VAL, NAN),
          "printf widths and %g");
    Check(Formats("0.1000000000000000055511151231257827021181583404541015625", "%.55f", 0.1),
          "printf of 0.1 exactly");
    Check(Formats("2.5 2 4", "%.1f %.0f %.0f", 2.5, 2.5, 3.5), "printf rounds ties to even");
#if __LDBL_MANT_DIG__ == 64
    Check(Formats("0.1000000000000000000013553", "%.25Lf", 0.1L), "printf of an x87 long double");
#elif __LDBL_MANT_DIG__ == 113
    Check(Formats("0.1000000000000000000000000", "%.25Lf", 0.1L), "printf of a quad long double");
#endif

    char* end = nullptr;
    const char number[] = "  -1.25e3xyz";
    Check(strtod(number, &end) == -1250.0 && end == number + 9, "strtod");
    Check(strtod("0x1.8p1", nullptr) == 3.0 && atof("2.5") == 2.5, "strtod hex and atof");
    Check(strtof("0.1", nullptr) == 0.1f, "strtof");
    const long double parsed = strtold("0.1", nullptr);
    const long double literal = 0.1L;
    // An x87 long double fills 16 bytes, but only the first 10 hold the value.
    const size_t value_bytes = __LDBL_MANT_DIG__ == 64 ? 10 : sizeof(long double);
    Check(memcmp(&parsed, &literal, value_bytes) == 0, "strtold");
    errno = 0;
    Check(isinf(strtod("1e400", nullptr)) && errno == ERANGE, "strtod overflow");
    Check(isnan(strtod("nan", nullptr)), "strtod NaN");

    double value = 0;
    float single = 0;
    Check(sscanf("6.25 0.5", "%lf %f", &value, &single) == 2 && value == 6.25 && single == 0.5f,
          "sscanf floats");

    Check(sqrt(2.0) * sqrt(2.0) - 2.0 < 1e-15 && sqrt(16.0) == 4.0, "sqrt");
    Check(Near(sin(M_PI / 6), 0.5, 1e-15) && Near(cos(M_PI / 3), 0.5, 1e-15) &&
              Near(tan(M_PI / 4), 1.0, 1e-15),
          "sin, cos, and tan");
    Check(Near(exp(1.0), M_E, 1e-15) && Near(log(M_E), 1.0, 1e-15) && log2(1024.0) == 10.0 &&
              Near(log10(1000.0), 3.0, 1e-15),
          "exp and the logarithms");
    Check(pow(2.0, 10.0) == 1024.0 && Near(pow(2.0, 0.5), M_SQRT2, 1e-15), "pow");
    // The product 1 - 2^-60 rounds to 1, so only a single rounding keeps the -2^-60.
    Check(fma(1 + 0x1p-30, 1 - 0x1p-30, -1.0) == -0x1p-60 &&
              fmaf(1 + 0x1p-12f, 1 - 0x1p-12f, -1.0f) == -0x1p-24f,
          "fma and fmaf");
    errno = 0;
    Check(isnan(fma(INFINITY, 0.0, 1.0)) && errno == EDOM, "fma of infinity times zero");
    errno = 0;
    Check(isinf(fma(1e300, 1e300, 1.0)) && errno == ERANGE, "fma overflow");
    Check(Near(atan2(1.0, 1.0), M_PI_4, 1e-15) && Near(asin(1.0), M_PI_2, 1e-15) &&
              Near(acos(-1.0), M_PI, 1e-15),
          "the inverse functions");
    Check(floor(-2.5) == -3.0 && ceil(-2.5) == -2.0 && round(-2.5) == -3.0 && trunc(-2.5) == -2.0 &&
              fmod(10.0, 3.0) == 1.0,
          "rounding and fmod");
    Check(rint(2.5) == 2.0 && rint(-3.5) == -4.0 && nearbyint(0.5) == 0.0 && rintf(1.5f) == 2.0f &&
              nearbyintf(-0.5f) == 0.0f && signbit(nearbyintf(-0.5f)),
          "rint and nearbyint round ties to even");
    Check(remainder(10.0, 3.0) == 1.0 && remainder(11.0, 3.0) == -1.0 &&
              remainder(5.0, 2.0) == 1.0 && remainder(7.0, 2.0) == -1.0 &&
              remainderf(-6.5f, 2.0f) == -0.5f,
          "remainder");
    int exponent = 0;
    Check(frexp(48.0, &exponent) == 0.75 && exponent == 6 && ldexp(0.75, 6) == 48.0, "frexp");
    errno = 0;
    Check(isnan(log(-1.0)) && errno == EDOM, "log of a negative number");
    errno = 0;
    Check(isinf(exp(1000.0)) && errno == ERANGE, "exp overflow");
    errno = 0;
    Check(isinf(pow(0.0, -1.0)) && errno == ERANGE, "pow pole");
    Check(sqrtf(2.25f) == 1.5f && Near(sinf(1.0f), 0.841470985, 1e-7), "float functions");
    CheckWideIntegers();
#if defined(__x86_64__)
    CheckLongDouble();
#endif

    // Lots of floating-point work while other programs run, checked against a known sum.
    double sum = 0;
    for (int term = 1; term <= 200000; ++term)
    {
        sum += 1.0 / (static_cast<double>(term) * term);
    }
    Check(Near(sum, M_PI * M_PI / 6, 1e-5), "a long floating-point loop");
}

void CheckAssert()
{
    const uint64_t child = FeatherOS::User::Spawn("libctest assert");
    uint64_t status = 0;
    Check(!FeatherOS::User::IsSyscallError(child) &&
              !FeatherOS::User::IsSyscallError(FeatherOS::User::Wait(child, &status)) &&
              status == FeatherOS::User::ExitStatusSignalBase + SIGABRT,
          "a failed assert aborts with SIGABRT");
    assert(passed_checks > 0);
}

int siginfo_signal = 0;

void SignalInformationHandler(int signal, siginfo_t* information, void* /*context*/)
{
    siginfo_signal = information != nullptr && information->si_signo == signal ? signal : -1;
}

// The calls a ported toolchain makes that FeatherOS answers with fixed values or ENOSYS.
void CheckToolchainStubs()
{
    char host[HOST_NAME_MAX + 1];
    Check(gethostname(host, sizeof(host)) == 0 && strcmp(host, "featheros") == 0, "gethostname");
    Check(gethostname(host, 9) == -1 && errno == ENAMETOOLONG, "gethostname short buffer");
    Check(sethostname("x", 1) == -1 && errno == ENOSYS, "sethostname");
    utsname name = {};
    Check(uname(&name) == 0 && strcmp(name.sysname, "FeatherOS") == 0 &&
              strcmp(name.nodename, "featheros") == 0,
          "uname");

    rlimit limits = {};
    Check(getrlimit(RLIMIT_STACK, &limits) == 0 && limits.rlim_cur == 8 * 1024 * 1024 - 4096 &&
              limits.rlim_max == limits.rlim_cur,
          "RLIMIT_STACK");
    Check(getrlimit(RLIMIT_AS, &limits) == 0 && limits.rlim_cur == RLIM_INFINITY, "RLIMIT_AS");
    Check(setrlimit(RLIMIT_STACK, &limits) == -1 && errno == EPERM, "setrlimit RLIMIT_STACK");
    Check(getrlimit(RLIMIT_NOFILE, &limits) == 0 && limits.rlim_cur > 0, "RLIMIT_NOFILE");
    rusage usage = {};
    usage.ru_maxrss = 1;
    Check(getrusage(RUSAGE_SELF, &usage) == 0 && usage.ru_maxrss == 0, "getrusage");
    Check(getrusage(5, &usage) == -1 && errno == EINVAL, "getrusage who");
    timeval now = {};
    Check(gettimeofday(&now, nullptr) == 0 && now.tv_sec > 0 && now.tv_usec < 1000000,
          "gettimeofday");
    Check(sysconf(_SC_ARG_MAX) == ARG_MAX && ARG_MAX == 16384, "sysconf _SC_ARG_MAX");

    const int descriptor = open("/tmp/libctest-lock", O_RDWR | O_CREAT | O_TRUNC, 0600);
    struct flock lock = {};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    Check(descriptor >= 0 && fcntl(descriptor, F_SETLK, &lock) == 0, "F_SETLK");
    Check(fcntl(descriptor, F_GETLK, &lock) == 0 && lock.l_type == F_UNLCK, "F_GETLK");
    lock.l_type = 9;
    Check(fcntl(descriptor, F_SETLKW, &lock) == -1 && errno == EINVAL, "F_SETLKW bad type");
    close(descriptor);
    unlink("/tmp/libctest-lock");
    lock.l_type = F_RDLCK;
    Check(fcntl(descriptor, F_SETLK, &lock) == -1 && errno == EBADF, "F_SETLK closed");

    void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Check(page != MAP_FAILED && mprotect(page, 4096, PROT_READ) == -1 && errno == ENOSYS,
          "mprotect");
    munmap(page, 4096);
    Check(dlopen("libx.so", RTLD_NOW) == nullptr && dlerror() != nullptr, "dlopen");
    Check(fork() == -1 && errno == ENOSYS, "fork");

    void* aligned = aligned_alloc(64, 128);
    Check(aligned != nullptr && reinterpret_cast<uintptr_t>(aligned) % 64 == 0, "aligned_alloc");
    free(aligned);
    char message[64];
    Check(strerror_r(ENOENT, message, sizeof(message)) == 0 && message[0] != 0 &&
              strerror_r(ENOENT, message, 2) == ERANGE,
          "strerror_r");
    passwd entry = {};
    passwd* found = nullptr;
    char buffer[1024];
    Check(getpwuid_r(0, &entry, buffer, sizeof(buffer), &found) == 0 && found == &entry &&
              strcmp(entry.pw_name, "root") == 0,
          "getpwuid_r");
    Check(getpwnam_r("nobody-here", &entry, buffer, sizeof(buffer), &found) == 0 &&
              found == nullptr,
          "getpwnam_r unknown");
    Check(htole32(0x01020304U) == 0x01020304U && htobe16(0x0102) == 0x0201 &&
              be64toh(htobe64(0x0102030405060708ULL)) == 0x0102030405060708ULL,
          "endian.h");
    volatile uint64_t bits = 0xF0F0F0F0F0F0F0F1ULL;
    Check(__builtin_popcountll(bits) == 33 && EX_USAGE == 64, "popcount");

    stack_t alternate = {};
    alternate.ss_sp = buffer;
    alternate.ss_size = 16;
    Check(sigaltstack(&alternate, nullptr) == -1 && errno == ENOMEM, "sigaltstack small");
    stack_t previous = {};
    Check(sigaltstack(nullptr, &previous) == 0 && (previous.ss_flags & SS_DISABLE) != 0,
          "sigaltstack query");

    struct sigaction action = {};
    action.sa_sigaction = SignalInformationHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    struct sigaction old_action = {};
    Check(sigaction(SIGUSR1, &action, &old_action) == 0 && old_action.sa_handler == SIG_DFL,
          "sigaction SA_SIGINFO");
    Check(raise(SIGUSR1) == 0 && siginfo_signal == SIGUSR1, "SA_SIGINFO delivery");
    struct sigaction reset = {};
    reset.sa_handler = SIG_DFL;
    Check(sigaction(SIGUSR1, &reset, &old_action) == 0 && (old_action.sa_flags & SA_SIGINFO) != 0 &&
              old_action.sa_sigaction == SignalInformationHandler,
          "sigaction SA_SIGINFO query");
    Check(SIGSYS == 31 && SIGXCPU == 24 && SIGPROF == 27, "signal numbers");

    int status = 0;
    Check(wait4(-1, &status, WNOHANG, &usage) == -1 && errno == ECHILD, "wait4");
}

// What a linker does with its files: temp file next to the output, a large write, rename over the
// output, path chmod, dup3, fchownat, and a file mapping that must fail so readers fall back to
// read.
void CheckVectorsAndLocale()
{
    constexpr char Path[] = "/home/vectors.bin";
    unlink(Path);
    const int descriptor = open(Path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    char first[] = "hello ";
    char second[] = "vector ";
    char third[] = "world";
    iovec out[4] = {{first, 6}, {nullptr, 0}, {second, 7}, {third, 5}};
    Check(descriptor >= 0 && writev(descriptor, out, 4) == 18, "writev");
    char head[7] = {};
    char tail[12] = {};
    iovec in[2] = {{head, 6}, {tail, 12}};
    Check(lseek(descriptor, 0, SEEK_SET) == 0 && readv(descriptor, in, 2) == 18 &&
              memcmp(head, "hello ", 6) == 0 && memcmp(tail, "vector world", 12) == 0,
          "readv");
    Check(readv(descriptor, in, 2) == 0, "readv at end");
    Check(readv(descriptor, in, 0) == -1 && errno == EINVAL, "readv count");
    Check(lseek(descriptor, 3, SEEK_SET) == 3, "seek before pread");
    char word[7] = {};
    Check(pread(descriptor, word, 6, 6) == 6 && memcmp(word, "vector", 6) == 0 &&
              lseek(descriptor, 0, SEEK_CUR) == 3,
          "pread keeps the offset");
    Check(pwrite(descriptor, "WORLD", 5, 13) == 5 && lseek(descriptor, 0, SEEK_CUR) == 3,
          "pwrite keeps the offset");
    char end[6] = {};
    iovec one[1] = {{end, 5}};
    Check(preadv(descriptor, one, 1, 13) == 5 && memcmp(end, "WORLD", 5) == 0, "preadv");
    Check(pwritev(descriptor, out, 1, 18) == 6 && pread(descriptor, end, 5, 18) == 5 &&
              memcmp(end, "hello", 5) == 0,
          "pwritev");
    Check(pread(descriptor, word, 1, -1) == -1 && errno == EINVAL, "pread negative offset");
    int channel[2];
    Check(pipe(channel) == 0 && pread(channel[0], word, 1, 0) == -1 && errno == ESPIPE,
          "pread on a pipe");
    close(channel[0]);
    close(channel[1]);
    Check(fchmodat(AT_FDCWD, Path, 0600, 0) == 0, "fchmodat");
    struct stat status = {};
    Check(stat(Path, &status) == 0 && (status.st_mode & 0777) == 0600, "fchmodat mode");
    Check(fchmodat(AT_FDCWD, Path, 0600, AT_SYMLINK_NOFOLLOW) == -1 && errno == ENOTSUP,
          "fchmodat nofollow");
    Check(fchownat(AT_FDCWD, Path, static_cast<uid_t>(-1), static_cast<gid_t>(-1), 0) == 0,
          "fchownat");
    Check(fchownat(AT_FDCWD, Path, static_cast<uid_t>(-1), static_cast<gid_t>(-1),
                   AT_SYMLINK_NOFOLLOW) == 0,
          "fchownat nofollow");
    Check(fchownat(AT_FDCWD, Path, static_cast<uid_t>(-1), static_cast<gid_t>(-1),
                   AT_SYMLINK_FOLLOW) == -1 &&
              errno == EINVAL,
          "fchownat flags");
    Check(fchown(descriptor, static_cast<uid_t>(-1), static_cast<gid_t>(-1)) == 0,
          "fchown keeping both ids");
    const int copy = dup3(descriptor, 40, O_CLOEXEC);
    Check(copy == 40 && (fcntl(copy, F_GETFD) & FD_CLOEXEC) != 0, "dup3 close-on-exec");
    Check(dup3(descriptor, descriptor, 0) == -1 && errno == EINVAL, "dup3 same descriptor");
    Check(dup3(descriptor, 41, O_NONBLOCK) == -1 && errno == EINVAL, "dup3 flags");
    close(copy);
    close(descriptor);
    unlink(Path);

    Check(strcmp(setlocale(LC_ALL, nullptr), "C") == 0 && strcmp(setlocale(LC_ALL, ""), "C") == 0 &&
              setlocale(LC_CTYPE, "de_DE") == nullptr,
          "setlocale");
    const lconv* conventions = localeconv();
    Check(strcmp(conventions->decimal_point, ".") == 0 && conventions->frac_digits == CHAR_MAX,
          "localeconv");
    Check(strcmp(nl_langinfo(CODESET), "UTF-8") == 0 && strcmp(nl_langinfo(MON_2), "February") == 0,
          "nl_langinfo");
}

void CheckToolchainFiles()
{
    constexpr char Folder[] = "/home/toolfiles";
    constexpr size_t Chunk = 65536;
    constexpr size_t Chunks = 128;
    rmdir(Folder);
    Check(mkdir(Folder, 0755) == 0, "toolfiles mkdir");

    char name[64];
    snprintf(name, sizeof(name), "%s/a.outXXXXXX", Folder);
    char fixed[] = "/home/toolfiles/noXX";
    Check(mkstemp(fixed) == -1 && errno == EINVAL && strcmp(fixed, "/home/toolfiles/noXX") == 0,
          "mkstemp bad template");
    const int descriptor = mkstemp(name);
    struct stat status = {};
    Check(descriptor >= 0 && strcmp(name + strlen(name) - 6, "XXXXXX") != 0 &&
              fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && status.st_size == 0 &&
              (status.st_mode & 0777) == 0600,
          "mkstemp creates an empty 0600 file");
    Check(open(name, O_RDWR | O_CREAT | O_EXCL, 0600) == -1 && errno == EEXIST, "O_EXCL on it");

    auto* block = static_cast<unsigned char*>(malloc(Chunk));
    bool written = block != nullptr;
    for (size_t chunk = 0; written && chunk < Chunks; ++chunk)
    {
        for (size_t index = 0; index < Chunk; ++index)
        {
            block[index] = static_cast<unsigned char>(chunk * 7 + index);
        }
        written = write(descriptor, block, Chunk) == static_cast<ssize_t>(Chunk);
    }
    Check(written && fstat(descriptor, &status) == 0 &&
              status.st_size == static_cast<off_t>(Chunk * Chunks) && fsync(descriptor) == 0 &&
              fsync(-1) == -1 && errno == EBADF,
          "write 8 MiB, fstat and fsync");
    bool verified =
        block != nullptr && lseek(descriptor, 0, SEEK_END) == static_cast<off_t>(Chunk * Chunks);
    const size_t checked[] = {0, 77, Chunks - 1};
    for (const size_t chunk : checked)
    {
        const auto position = static_cast<off_t>(chunk * Chunk);
        verified = verified && lseek(descriptor, position, SEEK_SET) == position &&
                   read(descriptor, block, Chunk) == static_cast<ssize_t>(Chunk);
        for (size_t index = 0; verified && index < Chunk; index += 4093)
        {
            verified = block[index] == static_cast<unsigned char>(chunk * 7 + index);
        }
    }
    Check(verified, "lseek and read back inside the large file");

    void* mapped = mmap(nullptr, Chunk, PROT_READ, MAP_PRIVATE, descriptor, 0);
    Check(mapped == MAP_FAILED, "mmap of a file fails, so readers fall back to read");
    free(block);
    Check(close(descriptor) == 0, "close the large file");

    char output[64];
    snprintf(output, sizeof(output), "%s/a.out", Folder);
    Check(rename(name, output) == 0 && stat(name, &status) == -1 && errno == ENOENT &&
              stat(output, &status) == 0 && status.st_size == static_cast<off_t>(Chunk * Chunks),
          "rename the temp file to the output");
    const int again = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    Check(again >= 0 && fstat(again, &status) == 0 && status.st_size == 0 &&
              write(again, "done", 4) == 4 && close(again) == 0 && chmod(output, 0755) == 0 &&
              stat(output, &status) == 0 && status.st_size == 4 && (status.st_mode & 0100) != 0,
          "truncate by open, rewrite and chmod the output");
    char resolved[PATH_MAX];
    Check(realpath(output, resolved) != nullptr && strcmp(resolved, output) == 0, "realpath");

    char folder[] = "/home/toolfiles/dirXXXXXX";
    Check(mkdtemp(folder) == folder && stat(folder, &status) == 0 && S_ISDIR(status.st_mode) &&
              rmdir(folder) == 0,
          "mkdtemp");
    Check(unlink(output) == 0 && stat(output, &status) == -1 && errno == ENOENT &&
              rmdir(Folder) == 0,
          "unlink the output and remove the folder");
}

} // namespace

void CheckGitGaps()
{
    char path[32];
    strcpy(path, "/usr/lib/");
    Check(strcmp(basename(path), "lib") == 0, "basename drops a trailing slash");
    strcpy(path, "/usr/lib/");
    Check(strcmp(dirname(path), "/usr") == 0, "dirname of a path with a trailing slash");
    strcpy(path, "name");
    Check(strcmp(dirname(path), ".") == 0, "dirname of a bare name");
    strcpy(path, "/");
    Check(strcmp(basename(path), "/") == 0, "basename of the root");
    Check(getpagesize() == 4096, "getpagesize");
    Check(MAXPATHLEN == PATH_MAX && strcmp(_PATH_DEVNULL, "/dev/null") == 0, "param.h and paths.h");

    struct itimerval timer = {{1, 0}, {1, 0}};
    Check(setitimer(ITIMER_REAL, &timer, nullptr) == 0 && getitimer(ITIMER_REAL, &timer) == 0 &&
              timer.it_value.tv_sec == 0,
          "setitimer arms nothing");
    errno = 0;
    Check(setitimer(99, &timer, nullptr) == -1 && errno == EINVAL, "setitimer rejects a timer");
    openlog("libctest", LOG_PID, LOG_USER);
    syslog(LOG_INFO, "ignored %d", 1);
    closelog();
    errno = 0;
    Check(execl("/nonexistent", "x", static_cast<char*>(nullptr)) == -1 && errno == ENOSYS,
          "execl goes to execv");

    FILE* file = fopen(StreamFile, "w");
    Check(file != nullptr && fputs("one\n", file) >= 0, "freopen setup");
    FILE* again = freopen(StreamFile, "r", file);
    char text[16];
    Check(again == file && fgets(text, sizeof(text), again) != nullptr &&
              strcmp(text, "one\n") == 0,
          "freopen switches to reading");
    Check(freopen("/nonexistent-dir/x", "r", again) == nullptr, "freopen of a missing file fails");

    regex_t expression;
    Check(regcomp(&expression, "b+", REG_EXTENDED) == 0, "regcomp for REG_STARTEND");
    const char subject[] = "abbbcbb";
    regmatch_t match = {4, 7};
    Check(regexec(&expression, subject, 1, &match, REG_STARTEND) == 0 && match.rm_so == 5 &&
              match.rm_eo == 7,
          "REG_STARTEND reports offsets from the text");
    match = {0, 1};
    Check(regexec(&expression, subject, 1, &match, REG_STARTEND) == REG_NOMATCH,
          "REG_STARTEND limits the search");
    regfree(&expression);
}

int main(int argc, char** argv)
{
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "exit7") == 0)
    {
        return 7;
    }
    if (argc == 2 && strcmp(argv[1], "thread-local-exit") == 0)
    {
        return RunThreadLocalExitChild();
    }
    if (argc == 2 && strncmp(argv[1], "thread-", 7) == 0)
    {
        return RunThreadChild(argv[1]);
    }
    if (argc == 2 && strncmp(argv[1], "main-exit", 9) == 0)
    {
        return RunThreadChild(argv[1]);
    }
    if (argc == 2 && strncmp(argv[1], "session-", 8) == 0)
    {
        return RunSessionChild(strcmp(argv[1], "session-call") == 0);
    }
    if (argc == 2 && strncmp(argv[1], "background-", 11) == 0)
    {
        return RunBackgroundChild(argv[1]);
    }
    if (argc == 2 && strncmp(argv[1], "block-", 6) == 0)
    {
        return RunBlockedChild(argv[1]);
    }
    if (argc == 2 && strcmp(argv[1], "rlimit-child") == 0)
    {
        return RunLimitChild();
    }
    if (argc >= 3 && strcmp(argv[1], "probe") == 0)
    {
        return strcmp(argv[2], "refuse") == 0             ? ProbeRefusals()
               : strcmp(argv[2], "plain-child") == 0      ? ProbePlainChild()
               : strcmp(argv[2], "caps") == 0             ? ProbeCaps()
               : strcmp(argv[2], "ids") == 0 && argc == 4 ? ProbeIds(argv[3])
                                                          : Probe(argc, argv);
    }
    if (argc == 2 && strcmp(argv[1], "window-size") == 0)
    {
        return RunWindowSizeChild();
    }
    if (argc == 2 && strcmp(argv[1], "hang-up") == 0)
    {
        return RunHangUpChild();
    }
    if (argc == 2 && strcmp(argv[1], "raw-exit") == 0)
    {
        termios raw;
        if (tcgetattr(STDIN_FILENO, &raw) != 0)
        {
            return 1;
        }
        cfmakeraw(&raw);
        return tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0 && tcgetattr(STDIN_FILENO, &raw) == 0 &&
                       (raw.c_lflag & ICANON) == 0
                   ? 0
                   : 1;
    }
    if (argc == 2 && strcmp(argv[1], "stubs") == 0)
    {
        CheckToolchainStubs();
        CheckToolchainFiles();
        CheckVectorsAndLocale();
        printf("libctest: stubs ok, %llu checks of the toolchain stubs passed\n",
               static_cast<unsigned long long>(passed_checks));
        return 0;
    }
    // The child CheckAssert starts: a failed assert prints its message and aborts.
    if (argc == 2 && strcmp(argv[1], "assert") == 0)
    {
        assert(argc == 1);
        return 0;
    }
    CheckArguments(argc, argv);
    CheckStartup();
    CheckMemory();
    CheckMemoryCopy();
    CheckStrings();
    CheckCharacterClasses();
    CheckIntegerParsing();
    CheckUnicodeConversion();
    CheckArithmetic();
    CheckSorting();
    CheckJumps();
    CheckConsoleDescriptors();
    CheckFileStatus();
    CheckProcessIds();
    CheckEnvironment();
    CheckAllocation();
    CheckHeapReuse();
    CheckFormatting();
    CheckFileStreams();
    CheckDescriptorFiles();
    CheckFixedParameterCalls();
    CheckDirectories();
    CheckFileModes();
    CheckAccountLookups();
    CheckPathLimits();
    CheckSymbolicLinks();
    CheckRename();
    CheckVirtualFiles();
    CheckAddressNames();
    CheckTime();
    CheckSpawn();
    CheckDiskPrograms();
    CheckSpawnAttributes();
    CheckSpawnExtras();
    CheckUserIds();
    CheckProcessGroups();
    CheckSessions();
    CheckSignalSets();
    CheckSignalHandlers();
    CheckKill();
    CheckStopAndContinue();
    CheckBackgroundTerminal();
    CheckProcessAccounting();
    CheckDescriptors();
    CheckDescriptorLimits();
    CheckLimitInheritance();
    CheckPollLimit();
    CheckPipes();
    CheckNonBlockingPipes();
    CheckNonBlockingSockets();
    CheckCloseWakesBlockedCalls();
    CheckSignalWakeups();
    CheckSystemCalls();
    CheckTerminalSettings();
    CheckPseudoTerminals();
    CheckThreads();
    CheckClockAndRwlock();
    CheckThreadLocalStorage();
    CheckSynchronization();
    CheckThreadKeys();
    CheckThreadSafeLibrary();
    CheckMemoryReturns();
    CheckScanning();
    CheckFloatingPoint();
    CheckAssert();
    CheckGitGaps();
    printf("libctest: %llu checks passed\n", static_cast<unsigned long long>(passed_checks));
    return 0;
}

// NOLINTEND(clang-analyzer-unix.Stream)
// NOLINTEND(clang-analyzer-unix.StdCLibraryFunctions)
// NOLINTEND(clang-analyzer-unix.cstring.NullArg)
// NOLINTEND(bugprone-suspicious-memory-comparison)
// NOLINTEND(bugprone-random-generator-seed)
// NOLINTEND(bugprone-unsafe-functions)
// NOLINTEND(bugprone-unchecked-string-to-number-conversion)
