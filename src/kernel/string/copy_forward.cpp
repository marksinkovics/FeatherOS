#include "kernel/string/copy_forward.h"

// memcpy calls this, so its loops must not become calls to memcpy.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

namespace FeatherOS::String
{

namespace
{

typedef uint32_t __attribute__((may_alias)) AliasedUint32;
typedef uint64_t __attribute__((may_alias)) AliasedUint64;

} // namespace

// A unit is only used when the addresses differ by a multiple of it, so an overlapping copy never
// reads a byte it has already written.
void CopyForward(uint8_t* destination, const uint8_t* source, size_t size)
{
    size_t index = 0;
    const uintptr_t target = reinterpret_cast<uintptr_t>(destination);
    const uintptr_t difference = target ^ reinterpret_cast<uintptr_t>(source);
    if ((difference & 3) == 0)
    {
        while (index < size && ((target + index) & 3) != 0)
        {
            destination[index] = source[index];
            ++index;
        }
        if ((difference & 7) == 0)
        {
            if (size - index >= 4 && ((target + index) & 7) != 0)
            {
                *reinterpret_cast<AliasedUint32*>(destination + index) =
                    *reinterpret_cast<const AliasedUint32*>(source + index);
                index += 4;
            }
            for (; size - index >= 8; index += 8)
            {
                *reinterpret_cast<AliasedUint64*>(destination + index) =
                    *reinterpret_cast<const AliasedUint64*>(source + index);
            }
        }
        for (; size - index >= 4; index += 4)
        {
            *reinterpret_cast<AliasedUint32*>(destination + index) =
                *reinterpret_cast<const AliasedUint32*>(source + index);
        }
    }
    for (; index < size; ++index)
    {
        destination[index] = source[index];
    }
}

} // namespace FeatherOS::String
