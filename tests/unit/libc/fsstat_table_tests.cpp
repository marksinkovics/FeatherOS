#include <catch2/catch_test_macros.hpp>

#include "libc/fsstat_table.h"

#include <string>
#include <string_view>
#include <vector>

namespace
{

namespace Fsstat = FeatherOS::LibC::Fsstat;

std::string PointOf(const std::string& text, const char* path)
{
    Fsstat::Entry entry{};
    if (!Fsstat::Find(text.data(), text.size(), path, &entry))
    {
        return "";
    }
    return std::string(entry.point, entry.point_length);
}

const std::string Nested = "/system 4096 0 0 0 0 ro\n"
                           "/ 1024 1000 250 512 100 rw\n"
                           "/tmp 4096 1024 1000 128 120 rw\n"
                           "/mnt 512 64 8 0 0 rw\n"
                           "/mnt/usb 2048 99 11 0 0 ro\n";

} // namespace

TEST_CASE("fsstat lines parse into their seven fields", "[libc][fsstat]")
{
    const std::string text = "/mnt/usb 2048 99 11 7 5 ro\n";
    const char* cursor = text.data();
    Fsstat::Entry entry{};
    REQUIRE(Fsstat::NextEntry(&cursor, text.data() + text.size(), &entry));
    CHECK(std::string_view(entry.point, entry.point_length) == "/mnt/usb");
    CHECK(entry.block_bytes == 2048);
    CHECK(entry.total_blocks == 99);
    CHECK(entry.free_blocks == 11);
    CHECK(entry.total_nodes == 7);
    CHECK(entry.free_nodes == 5);
    CHECK(entry.read_only);
    CHECK_FALSE(Fsstat::NextEntry(&cursor, text.data() + text.size(), &entry));
}

TEST_CASE("fsstat reading skips malformed lines and keeps the others", "[libc][fsstat]")
{
    const std::string text = "garbage\n"
                             "/a 1 2 3 4 5 xx\n"
                             "/b 1 2 3 4 ro\n"
                             "/c 1 2 3 4 5 rw extra\n"
                             "/d 1 2 99999999999999999999999 4 5 rw\n"
                             "/e 4096 2 1 0 0 rw";
    const char* cursor = text.data();
    std::vector<std::string> points;
    Fsstat::Entry entry{};
    while (Fsstat::NextEntry(&cursor, text.data() + text.size(), &entry))
    {
        points.emplace_back(entry.point, entry.point_length);
        CHECK_FALSE(entry.read_only);
    }
    CHECK(points == std::vector<std::string>{"/e"});
}

TEST_CASE("statvfs finds the longest mount point that is a parent of the path", "[libc][fsstat]")
{
    CHECK(PointOf(Nested, "/") == "/");
    CHECK(PointOf(Nested, "/home/mark/notes.txt") == "/");
    CHECK(PointOf(Nested, "/tmp") == "/tmp");
    CHECK(PointOf(Nested, "/tmp/a/b") == "/tmp");
    CHECK(PointOf(Nested, "/mnt") == "/mnt");
    CHECK(PointOf(Nested, "/mnt/other") == "/mnt");
    CHECK(PointOf(Nested, "/mnt/usb") == "/mnt/usb");
    CHECK(PointOf(Nested, "/mnt/usb/deep/file") == "/mnt/usb");
    CHECK(PointOf(Nested, "/system/init") == "/system");
}

TEST_CASE("a mount point is a parent by whole components only", "[libc][fsstat]")
{
    CHECK(PointOf(Nested, "/tmpfile") == "/");
    CHECK(PointOf(Nested, "/mnt/usbstick") == "/mnt");
    CHECK(PointOf(Nested, "/mntx") == "/");
}

TEST_CASE("without a root line a path outside every mount finds nothing", "[libc][fsstat]")
{
    const std::string text = "/tmp 4096 1 1 0 0 rw\n";
    CHECK(PointOf(text, "/other").empty());
    CHECK(PointOf(text, "/tmp/x") == "/tmp");
    CHECK(PointOf("", "/tmp").empty());
}

TEST_CASE("the matched line's counts come back with it", "[libc][fsstat]")
{
    Fsstat::Entry entry{};
    REQUIRE(Fsstat::Find(Nested.data(), Nested.size(), "/mnt/usb/f", &entry));
    CHECK(entry.block_bytes == 2048);
    CHECK(entry.free_blocks == 11);
    CHECK(entry.read_only);
    REQUIRE(Fsstat::Find(Nested.data(), Nested.size(), "/tmp/f", &entry));
    CHECK(entry.total_blocks == 1024);
    CHECK(entry.free_nodes == 120);
    CHECK_FALSE(entry.read_only);
}

TEST_CASE("an escaped mount point matches the path it stands for", "[libc][fsstat]")
{
    const std::string text = "/ 1024 1000 250 512 100 rw\n"
                             "/mnt/my\\040disk 512 64 8 0 0 rw\n"
                             "/mnt/a\\134b\\011c 512 32 4 0 0 rw\n";
    Fsstat::Entry entry{};
    REQUIRE(Fsstat::Find(text.data(), text.size(), "/mnt/my disk/file", &entry));
    CHECK(entry.total_blocks == 64);
    char point[64];
    REQUIRE(Fsstat::CopyPoint(entry, point, sizeof(point)) == 12);
    CHECK(std::string_view(point) == "/mnt/my disk");
    REQUIRE(Fsstat::Find(text.data(), text.size(), "/mnt/a\\b\tc", &entry));
    CHECK(entry.total_blocks == 32);
    REQUIRE(Fsstat::Find(text.data(), text.size(), "/mnt/my", &entry));
    CHECK(entry.total_blocks == 1000);
    // The longest by what it stands for, not by how long it is written.
    const std::string nested = "/a\\040b 1 1 0 0 0 rw\n/a\\040b/c 1 2 0 0 0 rw\n";
    REQUIRE(Fsstat::Find(nested.data(), nested.size(), "/a b/c/d", &entry));
    CHECK(entry.total_blocks == 2);
}

TEST_CASE("a mount point is copied whole or cut to the buffer", "[libc][fsstat]")
{
    const std::string text = "/a\\040b\\9 1 2 3 4 5 rw\n";
    const char* cursor = text.data();
    Fsstat::Entry entry{};
    REQUIRE(Fsstat::NextEntry(&cursor, text.data() + text.size(), &entry));
    char point[16];
    CHECK(Fsstat::CopyPoint(entry, point, sizeof(point)) == 6);
    CHECK(std::string_view(point) == "/a b\\9");
    char small[4];
    CHECK(Fsstat::CopyPoint(entry, small, sizeof(small)) == 3);
    CHECK(std::string_view(small) == "/a ");
}
