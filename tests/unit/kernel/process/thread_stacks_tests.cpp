#include <catch2/catch_test_macros.hpp>

#include "kernel/thread_stacks.h"

namespace
{

constexpr uint64_t StackTop = 0x700000100000;
constexpr uint64_t RegionPages = 64;
constexpr uint64_t Region = RegionPages * FeatherOS::ThreadStacks::PageSize;
constexpr uint64_t Page = FeatherOS::ThreadStacks::PageSize;

} // namespace

TEST_CASE("thread stack slots stack downward from the main stack")
{
    using FeatherOS::ThreadStacks::Bottom;
    using FeatherOS::ThreadStacks::Top;
    REQUIRE(Top(StackTop, RegionPages, 0) == StackTop);
    REQUIRE(Top(StackTop, RegionPages, 1) == StackTop - Region);
    REQUIRE(Top(StackTop, RegionPages, 15) == StackTop - 15 * Region);
    REQUIRE(Bottom(StackTop, RegionPages, 16) == StackTop - 16 * Region);
}

TEST_CASE("an address maps to its slot unless it is a guard page or outside every slot")
{
    using FeatherOS::ThreadStacks::Find;
    uint32_t slot = 99;
    REQUIRE(Find(StackTop, RegionPages, 16, StackTop - 1, &slot));
    REQUIRE(slot == 0);
    REQUIRE(Find(StackTop, RegionPages, 16, StackTop - Region + Page, &slot));
    REQUIRE(slot == 0);
    // Each region's lowest page is its guard, between it and the region below.
    REQUIRE_FALSE(Find(StackTop, RegionPages, 16, StackTop - Region + Page - 1, &slot));
    REQUIRE_FALSE(Find(StackTop, RegionPages, 16, StackTop - Region, &slot));
    REQUIRE(Find(StackTop, RegionPages, 16, StackTop - Region - 1, &slot));
    REQUIRE(slot == 1);
    REQUIRE(Find(StackTop, RegionPages, 16, StackTop - 15 * Region - 1, &slot));
    REQUIRE(slot == 15);
    REQUIRE_FALSE(Find(StackTop, RegionPages, 16, StackTop - 16 * Region + Page - 1, &slot));
    REQUIRE_FALSE(Find(StackTop, RegionPages, 16, StackTop - 16 * Region - 1, &slot));
    REQUIRE_FALSE(Find(StackTop, RegionPages, 16, StackTop, &slot));
    // With fewer slots in use, the regions below them are not stack.
    REQUIRE_FALSE(Find(StackTop, RegionPages, 1, StackTop - Region - 1, &slot));
}

TEST_CASE("an address in a stack grows on demand only while its slot is in use")
{
    using FeatherOS::ThreadStacks::FindInUse;
    uint32_t slot = 99;
    // Slot 0 and slot 2 in use: slot 1 was never started or has been joined.
    constexpr uint32_t InUse = 0b101;
    REQUIRE(FindInUse(StackTop, RegionPages, 16, InUse, StackTop - 1, &slot));
    REQUIRE(slot == 0);
    REQUIRE_FALSE(FindInUse(StackTop, RegionPages, 16, InUse, StackTop - Region - 1, &slot));
    REQUIRE(FindInUse(StackTop, RegionPages, 16, InUse, StackTop - 2 * Region - 1, &slot));
    REQUIRE(slot == 2);
    // Guard pages and addresses past the last slot are never stack.
    REQUIRE_FALSE(FindInUse(StackTop, RegionPages, 16, InUse, StackTop - Region, &slot));
    REQUIRE_FALSE(FindInUse(StackTop, RegionPages, 16, ~0U, StackTop - 16 * Region - 1, &slot));
    REQUIRE_FALSE(FindInUse(StackTop, RegionPages, 16, ~0U, StackTop, &slot));
}

TEST_CASE("a segment touching a stack region, its guard or the arguments page overlaps",
          "[R6-02]")
{
    using FeatherOS::ThreadStacks::Overlaps;
    constexpr uint64_t Above = 2 * Page;
    constexpr uint64_t Bottom = StackTop - 16 * Region;
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, StackTop - Page, Page));
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, StackTop - 5 * Region, 1));
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, StackTop + Page, Page));
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, Bottom, 1));
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, Bottom - Page, Page + 1));
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, Bottom - 4 * Region, 8 * Region));
    // A segment past the end of the address space is refused too.
    REQUIRE(Overlaps(StackTop, RegionPages, 16, Above, UINT64_MAX - Page, 2 * Page));
}

TEST_CASE("a segment clear of the stack regions does not overlap", "[R6-02]")
{
    using FeatherOS::ThreadStacks::Overlaps;
    constexpr uint64_t Above = 2 * Page;
    constexpr uint64_t Bottom = StackTop - 16 * Region;
    REQUIRE_FALSE(Overlaps(StackTop, RegionPages, 16, Above, Bottom - Page, Page));
    REQUIRE_FALSE(Overlaps(StackTop, RegionPages, 16, Above, StackTop + Above, Page));
    REQUIRE_FALSE(Overlaps(StackTop, RegionPages, 16, Above, 0x400000, 0x100000));
    // An empty segment maps nothing, wherever it sits.
    REQUIRE_FALSE(Overlaps(StackTop, RegionPages, 16, Above, StackTop - Page, 0));
}
