#include "copy_bytes.h"

#include <stdint.h>

// With optimization, GCC turns the loops back into calls to memcpy, which calls this.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

namespace FeatherOS::LibC
{

namespace
{

// A byte loop costs about ten times as much as word copies in a program built at -O0, and a drag of
// the desktop copies a window's pixels every frame (design M40 A1f). Returns the bytes copied.
template <typename Word>
size_t CopyWords(unsigned char* to, const unsigned char* from, size_t count)
{
    typedef Word Aliased __attribute__((may_alias));
    size_t index = 0;
    while (index < count && (reinterpret_cast<uintptr_t>(to + index) & (sizeof(Word) - 1)) != 0)
    {
        to[index] = from[index];
        ++index;
    }
    for (; index + sizeof(Word) <= count; index += sizeof(Word))
    {
        *reinterpret_cast<Aliased*>(to + index) = *reinterpret_cast<const Aliased*>(from + index);
    }
    return index;
}

} // namespace

void CopyBytes(void* destination, const void* source, size_t count)
{
    auto* to = static_cast<unsigned char*>(destination);
    const auto* from = static_cast<const unsigned char*>(source);
    size_t index = 0;
    // Pixel rows are 4-aligned, so copies between rows of different x still go by 4 bytes.
    const uintptr_t offset = reinterpret_cast<uintptr_t>(to) ^ reinterpret_cast<uintptr_t>(from);
    if ((offset & (sizeof(uint64_t) - 1)) == 0)
    {
        index = CopyWords<uint64_t>(to, from, count);
    }
    else if ((offset & (sizeof(uint32_t) - 1)) == 0)
    {
        index = CopyWords<uint32_t>(to, from, count);
    }
    for (; index < count; ++index)
    {
        to[index] = from[index];
    }
}

} // namespace FeatherOS::LibC
