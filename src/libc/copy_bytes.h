#ifndef FEATHEROS_LIBC_COPY_BYTES_H
#define FEATHEROS_LIBC_COPY_BYTES_H

#include <stddef.h>

namespace FeatherOS::LibC
{

// What memcpy does: the ranges must not overlap. Words when both pointers sit at the same offset
// in a word, bytes at the ends and otherwise.
void CopyBytes(void* destination, const void* source, size_t count);

} // namespace FeatherOS::LibC

#endif
