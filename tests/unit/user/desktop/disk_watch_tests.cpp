#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/disk_watch.h"

using namespace FeatherOS::Desktop::Shell;

namespace
{

// 1000 MiB of 1 KiB blocks at "/": 5% is more than 16 MiB, so 16 MiB is the limit.
constexpr const char* Large = "/ 1024 1024000 16384 100 50 rw\n/tmp 4096 1024 0 128 0 rw\n";
constexpr const char* LargeFull = "/ 1024 1024000 16383 100 50 rw\n";
// 4000 KiB at "/home": the limit is 5%, 200 blocks.
constexpr const char* HomeFull = "/ 1024 1024000 500000 100 50 rw\n/home 1024 4000 199 10 5 rw\n";
constexpr const char* HomeFine = "/ 1024 1024000 500000 100 50 rw\n/home 1024 4000 200 10 5 rw\n";

} // namespace

TEST_CASE("the disk is almost full below 5% or 16 MiB, the smaller (T11)", "[shell][disk-watch]")
{
    DiskWatch watch;
    CHECK(watch.Read(Large, "/home/feather").empty());
    CHECK(watch.Read(LargeFull, "/home/feather") == "The disk is almost full. 15 MB are left");
    // Once in a session.
    CHECK(watch.Read(LargeFull, "/home/feather").empty());
    CHECK(watch.Read(HomeFull, "/home/feather").empty());
}

TEST_CASE("the home's volume counts too", "[shell][disk-watch]")
{
    DiskWatch watch;
    CHECK(watch.Read(HomeFine, "/home/feather").empty());
    CHECK(watch.Read(HomeFull, "/homes/feather").empty());
    CHECK(watch.Read(HomeFull, "").empty());
    CHECK(watch.Read(HomeFull, "/home/feather") == "The disk is almost full. 0 MB are left");
}

TEST_CASE("a volume that is read-only or has no counts is not full", "[shell][disk-watch]")
{
    DiskWatch watch;
    CHECK(watch.Read("/ 1024 1000 0 0 0 ro\n/system 4096 0 0 0 0 rw\n", "/system").empty());
    CHECK(watch.Read("garbage", "/home").empty());
    CHECK(watch.Read("", "/home").empty());
}
