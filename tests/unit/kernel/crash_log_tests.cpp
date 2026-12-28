#include <catch2/catch_test_macros.hpp>

#include "kernel/crash_log.h"

#include <cstring>
#include <string>

using namespace FeatherOS;

namespace
{

CrashLog::Record Make(uint64_t pid, const char* name, int signal)
{
    CrashLog::Record record = {};
    record.process_id = pid;
    std::strncpy(record.name, name, sizeof(record.name) - 1);
    record.signal = signal;
    record.uptime_milliseconds = 1234;
    record.program_counter = 0x400123;
    record.stack_pointer = 0x7fff0000;
    record.fault_address = 0x10;
    record.image_base = 0x400000;
    record.frame_count = 2;
    record.frames[0] = 0x400200;
    record.frames[1] = 0x400300;
    return record;
}

std::string Text()
{
    static char buffer[CrashLog::MaximumFileSize];
    const size_t length = CrashLog::Format(buffer, sizeof(buffer));
    REQUIRE(length == std::strlen(buffer));
    return std::string(buffer, length);
}

} // namespace

TEST_CASE("an empty crash log prints only its total")
{
    CrashLog::Reset();
    REQUIRE(Text() == "crashes 0\n");
}

TEST_CASE("a crash block names the program, the signal, the addresses and the frames")
{
    CrashLog::Reset();
    CrashLog::Add(Make(7, "swiftui", 11));
    const std::string text = Text();
    REQUIRE(text.starts_with("crashes 1\ncrash 1 pid 7 swiftui at 1234 ms\n signal 11 pc "));
    REQUIRE(text.find("pc 0x0000000000400123") != std::string::npos);
    REQUIRE(text.find("address 0x0000000000000010") != std::string::npos);
    REQUIRE(text.find("pc-image 0x0000000000000123") != std::string::npos);
    REQUIRE(text.find(" #1 0x0000000000400300 image+0x0000000000000300\n") != std::string::npos);
}

TEST_CASE("the ring keeps the newest eight crashes, newest first, and counts them all")
{
    CrashLog::Reset();
    for (uint64_t pid = 1; pid <= 11; ++pid)
    {
        CrashLog::Add(Make(pid, "prog", 6));
    }
    REQUIRE(CrashLog::Total() == 11);
    const std::string text = Text();
    REQUIRE(text.starts_with("crashes 11\ncrash 11 pid 11 "));
    REQUIRE(text.find("crash 4 pid 4 ") != std::string::npos);
    REQUIRE(text.find("crash 3 pid 3 ") == std::string::npos);
}

TEST_CASE("a small buffer gets whole blocks only")
{
    CrashLog::Reset();
    CrashLog::Add(Make(1, "a", 11));
    CrashLog::Add(Make(2, "b", 11));
    char small[160];
    const size_t length = CrashLog::Format(small, sizeof(small));
    const std::string text(small, length);
    REQUIRE(text.starts_with("crashes 2\n"));
    REQUIRE(text.find("pid 1") == std::string::npos);
    REQUIRE(text.back() == '\n');
}
