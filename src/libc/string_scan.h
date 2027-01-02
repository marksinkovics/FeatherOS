#ifndef FEATHEROS_LIBC_STRING_SCAN_H
#define FEATHEROS_LIBC_STRING_SCAN_H

#include <stddef.h>

namespace FeatherOS::LibC
{

// memcmp: -1, 0 or 1 by the first differing byte, as unsigned values.
int CompareBytes(const void* left, const void* right, size_t count);

// memchr: the first byte equal to value in the first count bytes, or null.
const void* FindByte(const void* bytes, unsigned char value, size_t count);

// strnlen: bytes before the first terminator, at most maximum. Reads stay inside the aligned
// 16-byte blocks that hold bytes up to the terminator, so they never cross a page.
size_t BoundedLength(const char* text, size_t maximum);

// strncmp: the difference of the first differing bytes (as unsigned), stopping at a terminator
// or after count bytes. strcmp is this with count = SIZE_MAX.
int CompareStrings(const char* left, const char* right, size_t count);

} // namespace FeatherOS::LibC

#endif
