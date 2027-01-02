#include "string_scan.h"

#include <stdint.h>

#if defined(__x86_64__)
#include <emmintrin.h>
#define FEATHEROS_SCAN_VECTOR 1
#elif defined(__aarch64__)
#include <arm_neon.h>
#define FEATHEROS_SCAN_VECTOR 1
#endif

// With optimization, GCC turns the loops back into calls to memcmp and strlen, which call this.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

// The string scans read whole blocks up to a page end, past the terminator the buffer may end at.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FEATHEROS_NO_ASAN __attribute__((no_sanitize("address")))
#endif
#endif
#ifndef FEATHEROS_NO_ASAN
#define FEATHEROS_NO_ASAN
#endif

namespace FeatherOS::LibC
{

#if defined(FEATHEROS_SCAN_VECTOR)

namespace
{

constexpr size_t Block = 16;
constexpr size_t PageSize = 4096;

#if defined(__x86_64__)

typedef __m128i Bytes;
// One bit per byte.
typedef uint32_t Mask;
constexpr unsigned MaskShift = 0;

inline Bytes Load(const unsigned char* address)
{
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(address));
}

inline Bytes LoadAligned(const unsigned char* address)
{
    return _mm_load_si128(reinterpret_cast<const __m128i*>(address));
}

inline Mask Equal(Bytes a, Bytes b)
{
    return static_cast<Mask>(_mm_movemask_epi8(_mm_cmpeq_epi8(a, b)));
}

inline Mask NotEqual(Bytes a, Bytes b)
{
    return Equal(a, b) ^ 0xFFFFu;
}

inline Bytes Splat(unsigned char value)
{
    return _mm_set1_epi8(static_cast<char>(value));
}

inline Bytes Zero()
{
    return _mm_setzero_si128();
}

#else

typedef uint8x16_t Bytes;
// One nibble per byte.
typedef uint64_t Mask;
constexpr unsigned MaskShift = 2;

inline Bytes Load(const unsigned char* address)
{
    return vld1q_u8(address);
}

inline Bytes LoadAligned(const unsigned char* address)
{
    return vld1q_u8(address);
}

inline Mask Narrow(uint8x16_t bytes)
{
    return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(bytes), 4)), 0);
}

inline Mask Equal(Bytes a, Bytes b)
{
    return Narrow(vceqq_u8(a, b));
}

inline Mask NotEqual(Bytes a, Bytes b)
{
    return ~Equal(a, b);
}

inline Bytes Splat(unsigned char value)
{
    return vdupq_n_u8(value);
}

inline Bytes Zero()
{
    return vdupq_n_u8(0);
}

#endif

inline size_t First(Mask mask)
{
    return static_cast<size_t>(__builtin_ctzll(mask)) >> MaskShift;
}

inline int Order(unsigned char left, unsigned char right)
{
    return left < right ? -1 : 1;
}

} // namespace

int CompareBytes(const void* left, const void* right, size_t count)
{
    const auto* first = static_cast<const unsigned char*>(left);
    const auto* second = static_cast<const unsigned char*>(right);
    size_t index = 0;
    if (count >= Block)
    {
        for (; index + 2 * Block <= count; index += 2 * Block)
        {
            const Mask low = NotEqual(Load(first + index), Load(second + index));
            const Mask high = NotEqual(Load(first + index + Block), Load(second + index + Block));
            if ((low | high) != 0)
            {
                const size_t at = low != 0 ? index + First(low) : index + Block + First(high);
                return Order(first[at], second[at]);
            }
        }
        for (; index + Block <= count; index += Block)
        {
            const Mask mask = NotEqual(Load(first + index), Load(second + index));
            if (mask != 0)
            {
                const size_t at = index + First(mask);
                return Order(first[at], second[at]);
            }
        }
        // The last block overlaps what was compared, which was equal.
        const size_t tail = count - Block;
        if (index < count)
        {
            const Mask mask = NotEqual(Load(first + tail), Load(second + tail));
            if (mask != 0)
            {
                const size_t at = tail + First(mask);
                return Order(first[at], second[at]);
            }
        }
        return 0;
    }
    for (; index < count; ++index)
    {
        if (first[index] != second[index])
        {
            return Order(first[index], second[index]);
        }
    }
    return 0;
}

const void* FindByte(const void* bytes, unsigned char value, size_t count)
{
    const auto* cursor = static_cast<const unsigned char*>(bytes);
    size_t index = 0;
    if (count >= Block)
    {
        const Bytes pattern = Splat(value);
        for (; index + Block <= count; index += Block)
        {
            const Mask mask = Equal(Load(cursor + index), pattern);
            if (mask != 0)
            {
                return cursor + index + First(mask);
            }
        }
        if (index < count)
        {
            const Mask mask = Equal(Load(cursor + count - Block), pattern);
            if (mask != 0)
            {
                return cursor + count - Block + First(mask);
            }
        }
        return nullptr;
    }
    for (; index < count; ++index)
    {
        if (cursor[index] == value)
        {
            return cursor + index;
        }
    }
    return nullptr;
}

FEATHEROS_NO_ASAN size_t BoundedLength(const char* text, size_t maximum)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(text);
    size_t index = 0;
    while (index < maximum && (reinterpret_cast<uintptr_t>(bytes + index) & (Block - 1)) != 0)
    {
        if (bytes[index] == 0)
        {
            return index;
        }
        ++index;
    }
    const Bytes zero = Zero();
    for (; index < maximum; index += Block)
    {
        const Mask mask = Equal(LoadAligned(bytes + index), zero);
        if (mask != 0)
        {
            const size_t found = index + First(mask);
            return found < maximum ? found : maximum;
        }
    }
    return maximum;
}

FEATHEROS_NO_ASAN int CompareStrings(const char* left, const char* right, size_t count)
{
    const auto* first = reinterpret_cast<const unsigned char*>(left);
    const auto* second = reinterpret_cast<const unsigned char*>(right);
    size_t index = 0;
    const Bytes zero = Zero();
    while (index < count)
    {
        const bool inPage =
            (reinterpret_cast<uintptr_t>(first + index) & (PageSize - 1)) <= PageSize - Block &&
            (reinterpret_cast<uintptr_t>(second + index) & (PageSize - 1)) <= PageSize - Block;
        if (inPage)
        {
            const Bytes a = Load(first + index);
            // A terminator in the left block ends the scan; a terminator only on the right differs.
            const Mask stop = NotEqual(a, Load(second + index)) | Equal(a, zero);
            if (stop == 0)
            {
                index += Block;
                continue;
            }
            index += First(stop);
            if (index >= count)
            {
                return 0;
            }
            return static_cast<int>(first[index]) - static_cast<int>(second[index]);
        }
        if (first[index] != second[index] || first[index] == 0)
        {
            return static_cast<int>(first[index]) - static_cast<int>(second[index]);
        }
        ++index;
    }
    return 0;
}

#else

int CompareBytes(const void* left, const void* right, size_t count)
{
    const auto* first = static_cast<const unsigned char*>(left);
    const auto* second = static_cast<const unsigned char*>(right);
    for (size_t index = 0; index < count; ++index)
    {
        if (first[index] != second[index])
        {
            return first[index] < second[index] ? -1 : 1;
        }
    }
    return 0;
}

const void* FindByte(const void* bytes, unsigned char value, size_t count)
{
    const auto* cursor = static_cast<const unsigned char*>(bytes);
    for (size_t index = 0; index < count; ++index)
    {
        if (cursor[index] == value)
        {
            return cursor + index;
        }
    }
    return nullptr;
}

size_t BoundedLength(const char* text, size_t maximum)
{
    size_t length = 0;
    while (length < maximum && text[length] != '\0')
    {
        ++length;
    }
    return length;
}

int CompareStrings(const char* left, const char* right, size_t count)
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

#endif

} // namespace FeatherOS::LibC
