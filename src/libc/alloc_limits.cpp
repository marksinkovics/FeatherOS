#include "libc/alloc_limits.h"

namespace FeatherOS::LibC
{

size_t AlignedAllocationAlignment(size_t alignment)
{
    return alignment < sizeof(void*) ? sizeof(void*) : alignment;
}

bool IsAcceptableStackSize(size_t size)
{
    return size >= 16384;
}

} // namespace FeatherOS::LibC
