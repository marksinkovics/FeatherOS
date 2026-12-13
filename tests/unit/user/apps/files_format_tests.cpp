#include <catch2/catch_test_macros.hpp>

#include "libc/tz.h"
#include "user/apps/files/format.h"
#include "user/apps/files/properties.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace FeatherOS::FilesApp;
namespace Tz = FeatherOS::LibC::Tz;

TEST_CASE("sizes read in binary units and are cut, not rounded", "[files]")
{
    CHECK(FormatSize(0) == "0 bytes");
    CHECK(FormatSize(1) == "1 byte");
    CHECK(FormatSize(1023) == "1023 bytes");
    CHECK(FormatSize(1024) == "1.0 KiB");
    CHECK(FormatSize(1024 + 102) == "1.0 KiB");
    CHECK(FormatSize(1024 + 103) == "1.1 KiB");
    CHECK(FormatSize(1536) == "1.5 KiB");
    CHECK(FormatSize((1024ULL * 1024) - 1) == "1023.9 KiB");
    CHECK(FormatSize(1024ULL * 1024) == "1.0 MiB");
    CHECK(FormatSize(5ULL << 30) == "5.0 GiB");
    CHECK(FormatSize(UINT64_MAX) == "15.9 EiB");
}

TEST_CASE("the Changed row shows the zone's local time", "[files]")
{
    static Tz::Zone zone;
    std::ifstream stream(std::string(FEATHEROS_ZONEINFO_DIRECTORY) + "/Europe/Berlin",
                         std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(stream),
                                     std::istreambuf_iterator<char>()};
    REQUIRE(zone.ParseFile(bytes.data(), bytes.size()));
    SetHostZone([](int64_t epoch) { return epoch + zone.At(epoch).offset; });

    const auto changed = [](int64_t epoch)
    {
        FileInfo info = {};
        info.changed = epoch;
        for (const InfoRow& row : InfoRows(info, "a.txt", "mark", "staff"))
        {
            if (row.label == "Changed")
            {
                return row.value;
            }
        }
        return std::string();
    };
    // Winter and summer time, the first across midnight.
    CHECK(changed(1700000000) == "2023-11-14 23:13");
    CHECK(changed(1720000000) == "2024-07-03 11:46");
    SetHostZone(nullptr);
}

TEST_CASE("dates are UTC to the minute", "[files]")
{
    CHECK(FormatDate(0) == "1970-01-01 00:00");
    CHECK(FormatDate(951782400 + 13 * 3600 + 7 * 60) == "2000-02-29 13:07");
    CHECK(FormatDate(1700000000) == "2023-11-14 22:13");
    CHECK(FormatDate(86399) == "1970-01-01 23:59");
    CHECK(FormatDate(-1) == "-");
}
