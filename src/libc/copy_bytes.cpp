#include "copy_bytes.h"

#include <stdint.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#if defined(__x86_64__)
#define FEATHEROS_COPY_SSE2 1
#endif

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
    constexpr size_t Unroll = 4;
    // Loads before stores: a forward overlap (destination below source) stays correct.
    for (; index + Unroll * sizeof(Word) <= count; index += Unroll * sizeof(Word))
    {
        const Word a = *reinterpret_cast<const Aliased*>(from + index);
        const Word b = *reinterpret_cast<const Aliased*>(from + index + sizeof(Word));
        const Word c = *reinterpret_cast<const Aliased*>(from + index + 2 * sizeof(Word));
        const Word d = *reinterpret_cast<const Aliased*>(from + index + 3 * sizeof(Word));
        *reinterpret_cast<Aliased*>(to + index) = a;
        *reinterpret_cast<Aliased*>(to + index + sizeof(Word)) = b;
        *reinterpret_cast<Aliased*>(to + index + 2 * sizeof(Word)) = c;
        *reinterpret_cast<Aliased*>(to + index + 3 * sizeof(Word)) = d;
    }
    for (; index + sizeof(Word) <= count; index += sizeof(Word))
    {
        *reinterpret_cast<Aliased*>(to + index) = *reinterpret_cast<const Aliased*>(from + index);
    }
    return index;
}

} // namespace

#if defined(FEATHEROS_COPY_SSE2)

namespace
{

typedef long long Vector __attribute__((vector_size(16), may_alias, aligned(1)));

template <typename Type> Type Load(const unsigned char* address)
{
    Type value;
    __builtin_memcpy(&value, address, sizeof(Type));
    return value;
}

template <typename Type> void Store(unsigned char* address, Type value)
{
    __builtin_memcpy(address, &value, sizeof(Type));
}

// Every load happens before the stores that could overwrite it, so a forward overlap
// (destination below source) is as safe as in the portable version. Unaligned accesses are
// free on x86.
void CopySmall(unsigned char* to, const unsigned char* from, size_t count)
{
    if (count >= 8)
    {
        const auto first = Load<uint64_t>(from);
        const auto last = Load<uint64_t>(from + count - 8);
        Store(to, first);
        Store(to + count - 8, last);
    }
    else if (count >= 4)
    {
        const auto first = Load<uint32_t>(from);
        const auto last = Load<uint32_t>(from + count - 4);
        Store(to, first);
        Store(to + count - 4, last);
    }
    else if (count >= 2)
    {
        const auto first = Load<uint16_t>(from);
        const auto last = Load<uint16_t>(from + count - 2);
        Store(to, first);
        Store(to + count - 2, last);
    }
    else if (count == 1)
    {
        *to = *from;
    }
}

} // namespace

void CopyBytes(void* destination, const void* source, size_t count)
{
    auto* to = static_cast<unsigned char*>(destination);
    const auto* from = static_cast<const unsigned char*>(source);
    if (count < 16)
    {
        CopySmall(to, from, count);
        return;
    }
    const auto last = Load<Vector>(from + count - 16);
    size_t index = 0;
    for (; index + 64 <= count; index += 64)
    {
        const auto a = Load<Vector>(from + index);
        const auto b = Load<Vector>(from + index + 16);
        const auto c = Load<Vector>(from + index + 32);
        const auto d = Load<Vector>(from + index + 48);
        Store(to + index, a);
        Store(to + index + 16, b);
        Store(to + index + 32, c);
        Store(to + index + 48, d);
    }
    for (; index + 16 <= count; index += 16)
    {
        Store(to + index, Load<Vector>(from + index));
    }
    Store(to + count - 16, last);
}

#else

void CopyBytes(void* destination, const void* source, size_t count)
{
    auto* to = static_cast<unsigned char*>(destination);
    const auto* from = static_cast<const unsigned char*>(source);
    size_t index = 0;
#if defined(__aarch64__)
    if (count >= 64)
    {
        // Aligned stores only: the destination may be device memory. Loads come before stores in
        // each block, so a forward overlap (destination below source) stays correct.
        while ((reinterpret_cast<uintptr_t>(to + index) & 15) != 0)
        {
            to[index] = from[index];
            ++index;
        }
        for (; index + 64 <= count; index += 64)
        {
            const uint8x16_t a = vld1q_u8(from + index);
            const uint8x16_t b = vld1q_u8(from + index + 16);
            const uint8x16_t c = vld1q_u8(from + index + 32);
            const uint8x16_t d = vld1q_u8(from + index + 48);
            vst1q_u8(to + index, a);
            vst1q_u8(to + index + 16, b);
            vst1q_u8(to + index + 32, c);
            vst1q_u8(to + index + 48, d);
        }
        for (; index < count; ++index)
        {
            to[index] = from[index];
        }
        return;
    }
#endif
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

#endif

} // namespace FeatherOS::LibC
