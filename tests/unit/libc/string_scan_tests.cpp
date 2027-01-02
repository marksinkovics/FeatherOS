#include <catch2/catch_test_macros.hpp>

#include "libc/string_scan.h"

#include <sys/mman.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace
{

using namespace FeatherOS::LibC;

int Sign(int value)
{
    return (value > 0) - (value < 0);
}

int ReferenceCompare(const unsigned char* a, const unsigned char* b, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (a[i] != b[i])
        {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

int ReferenceStrings(const unsigned char* a, const unsigned char* b, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (a[i] != b[i] || a[i] == 0)
        {
            return static_cast<int>(a[i]) - static_cast<int>(b[i]);
        }
    }
    return 0;
}

// The string ends flush against an inaccessible page, so a read past the terminator's page faults.
struct EdgeBuffer
{
    size_t page = 4096;
    unsigned char* base = nullptr;
    EdgeBuffer()
    {
        void* map = mmap(nullptr, 3 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        REQUIRE(map != MAP_FAILED);
        base = static_cast<unsigned char*>(map);
        mprotect(base + 2 * page, page, PROT_NONE);
    }
    ~EdgeBuffer()
    {
        munmap(base, 3 * page);
    }
    unsigned char* End() const
    {
        return base + 2 * page;
    }
};

} // namespace

TEST_CASE("CompareBytes matches a byte loop for every length and alignment", "[libc][string]")
{
    std::mt19937 random(7);
    alignas(16) unsigned char left[160 + 16];
    alignas(16) unsigned char right[160 + 16];
    for (size_t offsetA = 0; offsetA < 3; ++offsetA)
    {
        for (size_t offsetB = 0; offsetB < 17; offsetB += 5)
        {
            for (size_t count = 0; count <= 130; ++count)
            {
                for (auto& byte : left)
                {
                    byte = static_cast<unsigned char>(random());
                }
                std::memcpy(right, left, sizeof(right));
                const auto* a = left + offsetA;
                auto* b = right + offsetB;
                std::memcpy(b, a, count);
                REQUIRE(CompareBytes(a, b, count) == 0);
                for (size_t at = 0; at < count; at += (count > 40 ? 7 : 1))
                {
                    const unsigned char saved = b[at];
                    for (unsigned char value : {static_cast<unsigned char>(saved + 1),
                                                static_cast<unsigned char>(saved - 1),
                                                static_cast<unsigned char>(0x80 ^ saved)})
                    {
                        b[at] = value;
                        REQUIRE(CompareBytes(a, b, count) == ReferenceCompare(a, b, count));
                    }
                    b[at] = saved;
                }
            }
        }
    }
}

TEST_CASE("CompareBytes orders bytes as unsigned", "[libc][string]")
{
    const unsigned char low[20] = {1,  2,  3,  4,  5,  6,  7,  8,  9,  10,
                                   11, 12, 13, 14, 15, 16, 17, 18, 19, 0x7F};
    unsigned char high[20];
    std::memcpy(high, low, sizeof(low));
    high[19] = 0x80;
    REQUIRE(CompareBytes(low, high, 20) == -1);
    REQUIRE(CompareBytes(high, low, 20) == 1);
    REQUIRE(CompareBytes(low, high, 19) == 0);
}

TEST_CASE("FindByte matches memchr", "[libc][string]")
{
    std::vector<unsigned char> data(200);
    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<unsigned char>(1 + i % 200);
    }
    for (size_t start = 0; start < 20; ++start)
    {
        for (size_t count = 0; count <= 150; ++count)
        {
            for (size_t target = 0; target < count; target += 3)
            {
                unsigned char value = data[start + target];
                const void* expected = std::memchr(data.data() + start, value, count);
                REQUIRE(FindByte(data.data() + start, value, count) == expected);
            }
            REQUIRE(FindByte(data.data() + start, 0, count) == nullptr);
            REQUIRE(FindByte(data.data() + start, 0xFF, count) ==
                    std::memchr(data.data() + start, 0xFF, count));
        }
    }
}

TEST_CASE("BoundedLength and CompareStrings never read past a page end", "[libc][string]")
{
    EdgeBuffer edge;
    for (size_t length = 0; length <= 70; ++length)
    {
        unsigned char* text = edge.End() - length - 1;
        std::memset(text, 'a', length);
        text[length] = 0;
        REQUIRE(BoundedLength(reinterpret_cast<const char*>(text), SIZE_MAX) == length);
        REQUIRE(BoundedLength(reinterpret_cast<const char*>(text), length + 1) == length);
        REQUIRE(BoundedLength(reinterpret_cast<const char*>(text), length) == length);
        if (length > 3)
        {
            REQUIRE(BoundedLength(reinterpret_cast<const char*>(text), 3) == 3);
        }
        std::vector<unsigned char> other(text, text + length + 1);
        REQUIRE(CompareStrings(reinterpret_cast<const char*>(text),
                               reinterpret_cast<const char*>(other.data()), SIZE_MAX) == 0);
        REQUIRE(CompareStrings(reinterpret_cast<const char*>(other.data()),
                               reinterpret_cast<const char*>(text), SIZE_MAX) == 0);
        if (length > 0)
        {
            other[length - 1] = 'b';
            REQUIRE(Sign(CompareStrings(reinterpret_cast<const char*>(text),
                                        reinterpret_cast<const char*>(other.data()), SIZE_MAX)) ==
                    -1);
        }
    }
}

TEST_CASE("CompareStrings matches a byte loop", "[libc][string]")
{
    std::mt19937 random(11);
    alignas(16) unsigned char left[96 + 16];
    alignas(16) unsigned char right[96 + 16];
    for (int round = 0; round < 20000; ++round)
    {
        const size_t offsetA = random() % 16;
        const size_t offsetB = random() % 16;
        const size_t length = random() % 70;
        for (size_t i = 0; i < sizeof(left); ++i)
        {
            left[i] = static_cast<unsigned char>(1 + random() % 255);
            right[i] = left[i];
        }
        left[offsetA + length] = 0;
        right[offsetB + length] = 0;
        std::memcpy(right + offsetB, left + offsetA, length);
        const size_t mutate = random() % 4;
        if (mutate == 1 && length > 0)
        {
            right[offsetB + random() % length] = static_cast<unsigned char>(1 + random() % 255);
        }
        else if (mutate == 2 && length > 0)
        {
            left[offsetA + random() % length] = 0;
        }
        else if (mutate == 3)
        {
            right[offsetB + length] = static_cast<unsigned char>(1 + random() % 255);
            right[offsetB + length + 1] = 0;
        }
        const size_t count = random() % 3 == 0 ? random() % 80 : SIZE_MAX;
        const int expected = ReferenceStrings(left + offsetA, right + offsetB, count);
        REQUIRE(CompareStrings(reinterpret_cast<const char*>(left + offsetA),
                               reinterpret_cast<const char*>(right + offsetB), count) == expected);
    }
}
