#ifndef FEATHEROS_LIBC_ALLOC_LIMITS_H
#define FEATHEROS_LIBC_ALLOC_LIMITS_H

#include <stddef.h>

namespace FeatherOS::LibC
{

// posix_memalign refuses alignments below a pointer's, which operator new accepts (an array of
// int); the request is raised to the pointer size.
size_t AlignedAllocationAlignment(size_t alignment);

// pthread_attr_setstacksize accepts and ignores sizes of at least this many bytes.
bool IsAcceptableStackSize(size_t size);

} // namespace FeatherOS::LibC

#endif
