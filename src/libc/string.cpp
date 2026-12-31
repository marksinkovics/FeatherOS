#include "copy_bytes.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

#if defined(__x86_64__)
#include <emmintrin.h>
#endif

// With optimization, GCC turns the loops in memset and memcpy back into calls to themselves unless
// loop distribution into library calls is off.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

namespace
{

bool Contains(const char* set, char character)
{
    for (; *set != '\0'; ++set)
    {
        if (*set == character)
        {
            return true;
        }
    }
    return false;
}

char* tokenizer_state = nullptr;

} // namespace

void* memcpy(void* destination, const void* source, size_t count)
{
    FeatherOS::LibC::CopyBytes(destination, source, count);
    return destination;
}

void* memmove(void* destination, const void* source, size_t count)
{
    auto* to = static_cast<unsigned char*>(destination);
    const auto* from = static_cast<const unsigned char*>(source);
    // Copying backwards is safe when the destination overlaps the end of the source.
    if (reinterpret_cast<uintptr_t>(to) <= reinterpret_cast<uintptr_t>(from) ||
        reinterpret_cast<uintptr_t>(to) - reinterpret_cast<uintptr_t>(from) >= count)
    {
        // Word copies read each word before writing the bytes behind it, so a forward overlap
        // (destination below source) is safe; a destination at or past the end cannot overlap.
        FeatherOS::LibC::CopyBytes(to, from, count);
    }
    else
    {
        for (size_t index = count; index > 0; --index)
        {
            to[index - 1] = from[index - 1];
        }
    }
    return destination;
}

void* memset(void* destination, int value, size_t count)
{
    auto* to = static_cast<unsigned char*>(destination);
    const auto byte = static_cast<unsigned char>(value);
    size_t index = 0;
#if defined(__x86_64__)
    if (count >= 16)
    {
        const __m128i pattern = _mm_set1_epi8(static_cast<char>(byte));
        for (; index + 64 <= count; index += 64)
        {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(to + index), pattern);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(to + index + 16), pattern);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(to + index + 32), pattern);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(to + index + 48), pattern);
        }
        for (; index + 16 <= count; index += 16)
        {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(to + index), pattern);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(to + count - 16), pattern);
        return destination;
    }
#endif
    while (index < count && (reinterpret_cast<uintptr_t>(to + index) & 7) != 0)
    {
        to[index++] = byte;
    }
    typedef uint64_t Aliased __attribute__((may_alias));
    const uint64_t pattern = byte * 0x0101010101010101ULL;
    for (; index + 8 <= count; index += 8)
    {
        *reinterpret_cast<Aliased*>(to + index) = pattern;
    }
    for (; index < count; ++index)
    {
        to[index] = byte;
    }
    return destination;
}

int memcmp(const void* left, const void* right, size_t count)
{
    const auto* first = static_cast<const unsigned char*>(left);
    const auto* second = static_cast<const unsigned char*>(right);
    typedef uint64_t Aliased __attribute__((may_alias));
    size_t index = 0;
    if (((reinterpret_cast<uintptr_t>(first) | reinterpret_cast<uintptr_t>(second)) & 7) == 0)
    {
        while (index + 8 <= count && *reinterpret_cast<const Aliased*>(first + index) ==
                                         *reinterpret_cast<const Aliased*>(second + index))
        {
            index += 8;
        }
    }
    for (; index < count; ++index)
    {
        if (first[index] != second[index])
        {
            return first[index] < second[index] ? -1 : 1;
        }
    }
    return 0;
}

void* memchr(const void* bytes, int value, size_t count)
{
    const auto* cursor = static_cast<const unsigned char*>(bytes);
    for (size_t index = 0; index < count; ++index)
    {
        if (cursor[index] == static_cast<unsigned char>(value))
        {
            return const_cast<unsigned char*>(cursor + index);
        }
    }
    return nullptr;
}

size_t strlen(const char* text)
{
    size_t length = 0;
#if defined(__x86_64__)
    // Aligned 16-byte reads never cross a page, so they cannot fault past the terminator.
    while ((reinterpret_cast<uintptr_t>(text + length) & 15) != 0)
    {
        if (text[length] == '\0')
        {
            return length;
        }
        ++length;
    }
    const __m128i zero = _mm_setzero_si128();
    for (;; length += 16)
    {
        const __m128i chunk = _mm_load_si128(reinterpret_cast<const __m128i*>(text + length));
        const int mask = _mm_movemask_epi8(_mm_cmpeq_epi8(chunk, zero));
        if (mask != 0)
        {
            return length + static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(mask)));
        }
    }
#else
    while ((reinterpret_cast<uintptr_t>(text + length) & 7) != 0)
    {
        if (text[length] == '\0')
        {
            return length;
        }
        ++length;
    }
    // An aligned 8-byte read never crosses a page, so it cannot fault past the terminator.
    typedef uint64_t Aliased __attribute__((may_alias));
    constexpr uint64_t Ones = 0x0101010101010101ULL;
    constexpr uint64_t Highs = 0x8080808080808080ULL;
    for (;; length += 8)
    {
        const uint64_t word = *reinterpret_cast<const Aliased*>(text + length);
        if (((word - Ones) & ~word & Highs) != 0)
        {
            break;
        }
    }
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
#endif
}

size_t strnlen(const char* text, size_t maximum)
{
    size_t length = 0;
    while (length < maximum && text[length] != '\0')
    {
        ++length;
    }
    return length;
}

char* strcpy(char* destination, const char* source)
{
    size_t index = 0;
    for (; source[index] != '\0'; ++index)
    {
        destination[index] = source[index];
    }
    destination[index] = '\0';
    return destination;
}

// Pads with terminators up to count, and leaves the result unterminated if source is that long.
char* strncpy(char* destination, const char* source, size_t count)
{
    size_t index = 0;
    for (; index < count && source[index] != '\0'; ++index)
    {
        destination[index] = source[index];
    }
    for (; index < count; ++index)
    {
        destination[index] = '\0';
    }
    return destination;
}

char* strcat(char* destination, const char* source)
{
    strcpy(destination + strlen(destination), source);
    return destination;
}

char* strncat(char* destination, const char* source, size_t count)
{
    char* end = destination + strlen(destination);
    size_t index = 0;
    for (; index < count && source[index] != '\0'; ++index)
    {
        end[index] = source[index];
    }
    end[index] = '\0';
    return destination;
}

int strcmp(const char* left, const char* right)
{
    for (; *left != '\0' && *left == *right; ++left, ++right)
    {
    }
    return static_cast<unsigned char>(*left) - static_cast<unsigned char>(*right);
}

int strncmp(const char* left, const char* right, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (left[index] != right[index] || left[index] == '\0')
        {
            return static_cast<unsigned char>(left[index]) -
                   static_cast<unsigned char>(right[index]);
        }
    }
    return 0;
}

// The terminator counts as part of the string, so strchr(text, '\0') finds the end.
char* strchr(const char* text, int character)
{
    for (;; ++text)
    {
        if (*text == static_cast<char>(character))
        {
            return const_cast<char*>(text);
        }
        if (*text == '\0')
        {
            return nullptr;
        }
    }
}

char* strrchr(const char* text, int character)
{
    const char* found = nullptr;
    for (;; ++text)
    {
        if (*text == static_cast<char>(character))
        {
            found = text;
        }
        if (*text == '\0')
        {
            return const_cast<char*>(found);
        }
    }
}

char* strstr(const char* text, const char* pattern)
{
    const size_t length = strlen(pattern);
    for (; *text != '\0' || length == 0; ++text)
    {
        if (strncmp(text, pattern, length) == 0)
        {
            return const_cast<char*>(text);
        }
    }
    return nullptr;
}

size_t strspn(const char* text, const char* accept)
{
    size_t length = 0;
    while (text[length] != '\0' && Contains(accept, text[length]))
    {
        ++length;
    }
    return length;
}

size_t strcspn(const char* text, const char* reject)
{
    size_t length = 0;
    while (text[length] != '\0' && !Contains(reject, text[length]))
    {
        ++length;
    }
    return length;
}

char* strpbrk(const char* text, const char* accept)
{
    text += strcspn(text, accept);
    return *text == '\0' ? nullptr : const_cast<char*>(text);
}

char* strtok_r(char* text, const char* separators, char** state)
{
    char* cursor = text != nullptr ? text : *state;
    if (cursor == nullptr)
    {
        return nullptr;
    }
    cursor += strspn(cursor, separators);
    if (*cursor == '\0')
    {
        *state = nullptr;
        return nullptr;
    }
    char* end = cursor + strcspn(cursor, separators);
    if (*end == '\0')
    {
        *state = nullptr;
    }
    else
    {
        *end = '\0';
        *state = end + 1;
    }
    return cursor;
}

char* strtok(char* text, const char* separators)
{
    return strtok_r(text, separators, &tokenizer_state);
}

char* strdup(const char* text)
{
    return strndup(text, SIZE_MAX);
}

char* strndup(const char* text, size_t maximum)
{
    const size_t length = strnlen(text, maximum);
    auto* copy = static_cast<char*>(malloc(length + 1));
    if (copy != nullptr)
    {
        memcpy(copy, text, length);
        copy[length] = '\0';
    }
    return copy;
}

int strncasecmp(const char* left, const char* right, size_t count)
{
    for (; count > 0; --count, ++left, ++right)
    {
        const int difference = tolower(static_cast<unsigned char>(*left)) -
                               tolower(static_cast<unsigned char>(*right));
        if (difference != 0 || *left == '\0')
        {
            return difference;
        }
    }
    return 0;
}

int strcasecmp(const char* left, const char* right)
{
    return strncasecmp(left, right, SIZE_MAX);
}

char* strsignal(int signal)
{
    const char* names[] = {
        "Unknown signal",
        "Hangup",
        "Interrupt",
        "Quit",
        "Illegal instruction",
        "Trace/breakpoint trap",
        "Aborted",
        "Bus error",
        "Floating point exception",
        "Killed",
        "User defined signal 1",
        "Segmentation fault",
        "User defined signal 2",
        "Broken pipe",
        "Alarm clock",
        "Terminated",
        "Stack fault",
        "Child exited",
        "Continued",
        "Stopped (signal)",
        "Stopped",
        "Stopped (tty input)",
        "Stopped (tty output)",
        "Urgent I/O condition",
        "CPU time limit exceeded",
        "File size limit exceeded",
        "Virtual timer expired",
        "Profiling timer expired",
        "Window changed",
    };
    const bool known = signal > 0 && signal < static_cast<int>(sizeof(names) / sizeof(names[0]));
    return const_cast<char*>(names[known ? signal : 0]);
}

char* strerror(int error)
{
    const char* message = "Unknown error";
    switch (error)
    {
    case 0:
        message = "Success";
        break;
    case EPERM:
        message = "Operation not permitted";
        break;
    case ENOENT:
        message = "No such file or directory";
        break;
    case ESRCH:
        message = "No such process";
        break;
    case EINTR:
        message = "Interrupted";
        break;
    case EIO:
        message = "Input/output error";
        break;
    case E2BIG:
        message = "Argument list too long";
        break;
    case ENOEXEC:
        message = "Exec format error";
        break;
    case EBADF:
        message = "Bad file descriptor";
        break;
    case ECHILD:
        message = "No child processes";
        break;
    case EAGAIN:
        message = "Resource temporarily unavailable";
        break;
    case ENOMEM:
        message = "Out of memory";
        break;
    case EFAULT:
        message = "Bad address";
        break;
    case EBUSY:
        message = "Device or resource busy";
        break;
    case EEXIST:
        message = "File exists";
        break;
    case ENOTDIR:
        message = "Not a directory";
        break;
    case EISDIR:
        message = "Is a directory";
        break;
    case EINVAL:
        message = "Invalid argument";
        break;
    case ENFILE:
        message = "Too many open files in system";
        break;
    case EMFILE:
        message = "Too many open files";
        break;
    case ENOTTY:
        message = "Not a terminal";
        break;
    case ENXIO:
        message = "No such device or address";
        break;
    case ENODEV:
        message = "No such device";
        break;
    case EFBIG:
        message = "File too large";
        break;
    case ENOSPC:
        message = "No space left on device";
        break;
    case ESPIPE:
        message = "Illegal seek";
        break;
    case EROFS:
        message = "Read-only file system";
        break;
    case EMLINK:
        message = "Too many links";
        break;
    case EPIPE:
        message = "Broken pipe";
        break;
    case EDOM:
        message = "Argument out of domain";
        break;
    case ERANGE:
        message = "Result out of range";
        break;
    case ENAMETOOLONG:
        message = "File name too long";
        break;
    case EXDEV:
        message = "Invalid cross-device link";
        break;
    case ETIMEDOUT:
        message = "Connection timed out";
        break;
    case ENOTSOCK:
        message = "Socket operation on non-socket";
        break;
    case EDESTADDRREQ:
        message = "Destination address required";
        break;
    case EMSGSIZE:
        message = "Message too long";
        break;
    case EPROTOTYPE:
        message = "Protocol wrong type for socket";
        break;
    case ENOPROTOOPT:
        message = "Protocol not available";
        break;
    case EPROTONOSUPPORT:
        message = "Protocol not supported";
        break;
    case EOPNOTSUPP:
        message = "Operation not supported";
        break;
    case EAFNOSUPPORT:
        message = "Address family not supported by protocol";
        break;
    case EADDRINUSE:
        message = "Address already in use";
        break;
    case EADDRNOTAVAIL:
        message = "Cannot assign requested address";
        break;
    case ENETDOWN:
        message = "Network is down";
        break;
    case ENETUNREACH:
        message = "Network is unreachable";
        break;
    case ECONNABORTED:
        message = "Software caused connection abort";
        break;
    case ECONNRESET:
        message = "Connection reset by peer";
        break;
    case ENOBUFS:
        message = "No buffer space available";
        break;
    case EISCONN:
        message = "Transport endpoint is already connected";
        break;
    case ENOTCONN:
        message = "Transport endpoint is not connected";
        break;
    case ESHUTDOWN:
        message = "The system is shutting down";
        break;
    case EACCES:
        message = "Permission denied";
        break;
    case ETOOMANYREFS:
        message = "Too many references: cannot splice";
        break;
    case ECONNREFUSED:
        message = "Connection refused";
        break;
    case EHOSTUNREACH:
        message = "No route to host";
        break;
    case EALREADY:
        message = "Operation already in progress";
        break;
    case EINPROGRESS:
        message = "Operation now in progress";
        break;
    case EDEADLK:
        message = "Resource deadlock avoided";
        break;
    case ENOSYS:
        message = "Function not implemented";
        break;
    case ENOTEMPTY:
        message = "Directory not empty";
        break;
    case ELOOP:
        message = "Too many levels of symbolic links";
        break;
    case EOVERFLOW:
        message = "Value too large for defined data type";
        break;
    case EILSEQ:
        message = "Illegal byte sequence";
        break;
    default:
        break;
    }
    // The standard's return type is not const, but callers must not modify the message.
    return const_cast<char*>(message);
}
