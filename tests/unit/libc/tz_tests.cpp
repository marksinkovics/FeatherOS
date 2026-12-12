#include <catch2/catch_test_macros.hpp>

#include "libc/tz.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{

namespace Tz = FeatherOS::LibC::Tz;

std::vector<uint8_t> ReadZone(const std::string& name)
{
    std::ifstream stream(std::string(FEATHEROS_ZONEINFO_DIRECTORY) + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

Tz::Zone Load(const std::string& name)
{
    const std::vector<uint8_t> bytes = ReadZone(name);
    Tz::Zone zone;
    REQUIRE(!bytes.empty());
    REQUIRE(zone.ParseFile(bytes.data(), bytes.size()));
    return zone;
}

constexpr int64_t BerlinSpring = 1774746000;
constexpr int64_t BerlinAutumn = 1792890000;
constexpr int64_t NewYorkSpring = 1772953200;

} // namespace

TEST_CASE("a file's table and footer give the offset and the abbreviation")
{
    const Tz::Zone berlin = Load("Europe/Berlin");
    CHECK(berlin.At(BerlinSpring - 1).offset == 3600);
    CHECK(std::string(berlin.At(BerlinSpring - 1).abbreviation) == "CET");
    CHECK(berlin.At(BerlinSpring).offset == 7200);
    CHECK(berlin.At(BerlinSpring).dst);
    CHECK(std::string(berlin.At(BerlinSpring).abbreviation) == "CEST");
    CHECK(berlin.At(BerlinAutumn - 1).offset == 7200);
    CHECK(berlin.At(BerlinAutumn).offset == 3600);
    CHECK(berlin.At(2540289600).offset == 7200);
    CHECK(berlin.At(2524651200).offset == 3600);

    const Tz::Zone new_york = Load("America/New_York");
    CHECK(new_york.At(NewYorkSpring - 1).offset == -5 * 3600);
    CHECK(new_york.At(NewYorkSpring).offset == -4 * 3600);
    CHECK(std::string(new_york.At(NewYorkSpring).abbreviation) == "EDT");

    const Tz::Zone sydney = Load("Australia/Sydney");
    CHECK(sydney.At(1768478400).offset == 11 * 3600);
    CHECK(sydney.At(1784116800).offset == 10 * 3600);
    CHECK(!sydney.At(1784116800).dst);

    CHECK(Load("Asia/Kolkata").At(1768478400).offset == 5 * 3600 + 1800);
    CHECK(std::string(Load("Asia/Kathmandu").At(1768478400).abbreviation) == "+0545");
    CHECK(Load("UTC").At(1768478400).offset == 0);
}

TEST_CASE("the instant before the first transition uses the first type")
{
    const Tz::Zone berlin = Load("Europe/Berlin");
    CHECK(std::string(berlin.At(-5000000000).abbreviation) == "LMT");
}

TEST_CASE("a local reading maps to one instant, the earlier or the one after a gap")
{
    const Tz::Zone berlin = Load("Europe/Berlin");
    CHECK(berlin.FromLocal(1774751400, -1) == BerlinSpring + 1800);
    CHECK(berlin.FromLocal(1792895400, -1) == BerlinAutumn - 1800);
    CHECK(berlin.FromLocal(1792895400, 1) == BerlinAutumn - 1800);
    CHECK(berlin.FromLocal(1792895400, 0) == BerlinAutumn + 1800);
    CHECK(berlin.FromLocal(1768478400 + 3600, -1) == 1768478400);
    CHECK(berlin.FromLocal(1784116800 + 7200, 1) == 1784116800);
}

TEST_CASE("a POSIX string gives the same rules as a file")
{
    Tz::Zone zone;
    REQUIRE(zone.ParsePosix("EST5EDT,M3.2.0,M11.1.0"));
    CHECK(zone.At(NewYorkSpring - 1).offset == -5 * 3600);
    CHECK(zone.At(NewYorkSpring).offset == -4 * 3600);
    CHECK(std::string(zone.StandardName()) == "EST");
    CHECK(std::string(zone.DaylightName()) == "EDT");

    REQUIRE(zone.ParsePosix("CET-1CEST,M3.5.0,M10.5.0/3"));
    CHECK(zone.At(BerlinSpring).offset == 7200);
    CHECK(zone.At(BerlinAutumn).offset == 3600);

    REQUIRE(zone.ParsePosix("<+0530>-5:30"));
    CHECK(zone.At(0).offset == 5 * 3600 + 1800);
    CHECK(std::string(zone.At(0).abbreviation) == "+0530");
    CHECK(std::string(zone.DaylightName()).empty());

    REQUIRE(zone.ParsePosix("AEST-10AEDT,M10.1.0,M4.1.0/3"));
    CHECK(zone.At(1768478400).offset == 11 * 3600);
    CHECK(zone.At(1784116800).offset == 10 * 3600);

    REQUIRE(zone.ParsePosix("AAA3BBB,J60,300/-1"));
    // J60 is March 1 in a year without a leap day; 02:00 at UTC-3 is 05:00 UTC.
    CHECK(zone.At(1772323200 + 5 * 3600).dst);
    CHECK(!zone.At(1772323200 + 5 * 3600 - 1).dst);
}

TEST_CASE("bad POSIX strings are refused and leave the zone alone")
{
    Tz::Zone zone;
    REQUIRE(zone.ParsePosix("JST-9"));
    for (const char* text : {"", "UT", "EST", "EST5EDT,M13.1.0,M11.1.0", "EST5EDT,M3.6.0,M11.1.0",
                             "EST5EDT,M3.2.0", "EST5EDT,J0,J5", "EST5EDT,M3.2.0/200,M11.1.0",
                             "EST25", "EST5EDT junk", "<ab>3", "<abcdefgh>3"})
    {
        CAPTURE(text);
        CHECK(!zone.ParsePosix(text));
    }
    CHECK(zone.At(0).offset == 9 * 3600);
    const std::string long_text = std::string(200, 'A') + "5";
    CHECK(!zone.ParsePosix(long_text.c_str()));
}

TEST_CASE("a damaged file is refused")
{
    const std::vector<uint8_t> good = ReadZone("Europe/Berlin");
    REQUIRE(!good.empty());
    Tz::Zone zone;
    CHECK(!zone.ParseFile(good.data(), 0));
    CHECK(!zone.ParseFile(good.data(), 43));
    for (size_t cut : {size_t{50}, good.size() / 2, good.size() - 1, good.size() - 5})
    {
        CHECK(!zone.ParseFile(good.data(), cut));
    }
    std::vector<uint8_t> broken = good;
    broken[0] = 'X';
    CHECK(!zone.ParseFile(broken.data(), broken.size()));
    broken = good;
    broken[4] = '1';
    CHECK(!zone.ParseFile(broken.data(), broken.size()));

    // The second header's counts: timecnt at 32, typecnt at 36 (of the header at `second`).
    const size_t second = 44 + (static_cast<size_t>(good[32]) << 24 | good[33] << 16 | good[34] << 8 | good[35]) * 5 +
                          (static_cast<size_t>(good[36]) << 24 | good[37] << 16 | good[38] << 8 | good[39]) * 6 +
                          (static_cast<size_t>(good[40]) << 24 | good[41] << 16 | good[42] << 8 | good[43]);
    REQUIRE(good[second] == 'T');
    broken = good;
    broken[second + 32] = 0x7f;
    CHECK(!zone.ParseFile(broken.data(), broken.size()));
    broken = good;
    broken[second + 36 + 3] = 0;
    CHECK(!zone.ParseFile(broken.data(), broken.size()));
    broken = good;
    broken[second + 36 + 2] = 1;
    CHECK(!zone.ParseFile(broken.data(), broken.size()));

    // Two transitions made equal.
    broken = good;
    const size_t times = second + 44;
    for (size_t index = 0; index < 8; ++index)
    {
        broken[times + 8 + index] = broken[times + index];
    }
    CHECK(!zone.ParseFile(broken.data(), broken.size()));

    // A type's offset beyond 26 hours.
    broken = good;
    const uint32_t transitions = good[second + 32] << 24 | good[second + 33] << 16 |
                                 good[second + 34] << 8 | good[second + 35];
    const size_t types = times + transitions * 9;
    broken[types] = 0x01;
    CHECK(!zone.ParseFile(broken.data(), broken.size()));

    // A footer that does not end with a newline.
    broken = good;
    broken.back() = 'x';
    CHECK(!zone.ParseFile(broken.data(), broken.size()));
}

TEST_CASE("zone names are checked before a file is opened")
{
    CHECK(Tz::ValidZoneName("Europe/Berlin"));
    CHECK(Tz::ValidZoneName("Etc/GMT+5"));
    CHECK(Tz::ValidZoneName("UTC"));
    CHECK(!Tz::ValidZoneName(""));
    CHECK(!Tz::ValidZoneName("/etc/passwd"));
    CHECK(!Tz::ValidZoneName("../etc/passwd"));
    CHECK(!Tz::ValidZoneName("a..b"));
    CHECK(!Tz::ValidZoneName("CET-1CEST,M3.5.0"));
    CHECK(!Tz::ValidZoneName(std::string(65, 'a').c_str()));
    CHECK(Tz::ValidZoneName(std::string(64, 'a').c_str()));
}

TEST_CASE("every shipped zone parses and has sane offsets")
{
    size_t count = 0;
    size_t bytes = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(FEATHEROS_ZONEINFO_DIRECTORY))
    {
        const std::string name = entry.path().filename().string();
        if (!entry.is_regular_file() || name == "VERSION" || name == "SHA256SUMS")
        {
            continue;
        }
        const std::vector<uint8_t> data = ReadZone(
            std::filesystem::relative(entry.path(), FEATHEROS_ZONEINFO_DIRECTORY).string());
        CAPTURE(entry.path().string());
        Tz::Zone zone;
        REQUIRE(zone.ParseFile(data.data(), data.size()));
        for (int64_t utc = -3000000000; utc < 4000000000; utc += 86400 * 17)
        {
            const Tz::Local local = zone.At(utc);
            REQUIRE(local.offset >= -Tz::MaxOffsetSeconds);
            REQUIRE(local.offset <= Tz::MaxOffsetSeconds);
            REQUIRE(local.abbreviation[0] != '\0');
        }
        ++count;
        bytes += data.size();
    }
    CHECK(count >= 400);
    CHECK(bytes < 300 * 1024);
}
