#include <catch2/catch_test_macros.hpp>

#include "libc/copy_bytes.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace
{

using FeatherOS::LibC::CopyBytes;

constexpr size_t Guard = 16;
constexpr unsigned char GuardByte = 0xA5;

// Not a loop the compiler may turn into a call to memcpy.
void ReferenceCopy(volatile unsigned char* to, const volatile unsigned char* from, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        to[index] = from[index];
    }
}

// What the sanitizers see too: a word access at an unaligned address is reported.
alignas(16) unsigned char source[4096 + 3 + 32];
alignas(16) unsigned char target[Guard + 16 + 4096 + 3 + Guard + 16];
alignas(16) unsigned char expected[sizeof(target)];

bool CopiesExactly(size_t destination_offset, size_t source_offset, size_t count)
{
    const size_t size = Guard + destination_offset + count + Guard;
    for (size_t index = 0; index < size; ++index)
    {
        target[index] = GuardByte;
        expected[index] = GuardByte;
    }
    ReferenceCopy(expected + Guard + destination_offset, source + source_offset, count);
    CopyBytes(target + Guard + destination_offset, source + source_offset, count);
    for (size_t index = 0; index < size; ++index)
    {
        if (target[index] != expected[index])
        {
            return false;
        }
    }
    return true;
}

void FillSource()
{
    for (size_t index = 0; index < sizeof(source); ++index)
    {
        source[index] = static_cast<unsigned char>(index * 7 + 3);
    }
}

} // namespace

TEST_CASE("libc.copy_bytes: every offset pair and length up to 80 copies exactly, guards intact",
          "[libc][copy_bytes]")
{
    FillSource();
    for (size_t destination = 0; destination < 16; ++destination)
    {
        for (size_t from = 0; from < 16; ++from)
        {
            for (size_t count = 0; count <= 80; ++count)
            {
                REQUIRE(CopiesExactly(destination, from, count));
            }
        }
    }
}

TEST_CASE("libc.copy_bytes: 4099 bytes at every offset pair", "[libc][copy_bytes]")
{
    FillSource();
    for (size_t destination = 0; destination < 16; ++destination)
    {
        for (size_t from = 0; from < 16; ++from)
        {
            REQUIRE(CopiesExactly(destination, from, 4096 + 3));
        }
    }
}

TEST_CASE("libc.copy_bytes: a pixel row between odd and even columns", "[libc][copy_bytes]")
{
    FillSource();
    for (size_t pixels = 0; pixels < 40; ++pixels)
    {
        REQUIRE(CopiesExactly(4, 0, pixels * 4));
        REQUIRE(CopiesExactly(0, 4, pixels * 4));
    }
}
