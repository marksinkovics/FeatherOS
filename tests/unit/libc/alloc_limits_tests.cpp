#include <catch2/catch_test_macros.hpp>

#include "libc/alloc_limits.h"

namespace LibC = FeatherOS::LibC;

TEST_CASE("an alignment below a pointer's is raised to the pointer size", "[libc][alloc_limits]")
{
    CHECK(LibC::AlignedAllocationAlignment(1) == sizeof(void*));
    CHECK(LibC::AlignedAllocationAlignment(4) == sizeof(void*));
    CHECK(LibC::AlignedAllocationAlignment(sizeof(void*)) == sizeof(void*));
}

TEST_CASE("an alignment of a pointer or more is kept", "[libc][alloc_limits]")
{
    CHECK(LibC::AlignedAllocationAlignment(16) == 16);
    CHECK(LibC::AlignedAllocationAlignment(4096) == 4096);
}

TEST_CASE("a stack size below 16 KiB is refused, 16 KiB and above accepted",
          "[libc][alloc_limits]")
{
    CHECK_FALSE(LibC::IsAcceptableStackSize(0));
    CHECK_FALSE(LibC::IsAcceptableStackSize(16383));
    CHECK(LibC::IsAcceptableStackSize(16384));
    CHECK(LibC::IsAcceptableStackSize(8u * 1024 * 1024));
}
