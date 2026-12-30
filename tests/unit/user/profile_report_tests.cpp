#include "user/profile_report.h"

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS;

namespace
{

User::ProfileRecord Record(uint64_t sequence, std::vector<uint64_t> frames)
{
    User::ProfileRecord record = {};
    record.sequence = sequence;
    record.depth = static_cast<uint32_t>(frames.size());
    for (size_t index = 0; index < frames.size(); ++index)
    {
        record.frames[index] = frames[index];
    }
    return record;
}

Profile::TableSymbolizer Symbols()
{
    Profile::TableSymbolizer symbols;
    symbols.Add(0x3000, "leaf");
    symbols.Add(0x1000, "main");
    symbols.Add(0x2000, "work");
    symbols.Finish();
    return symbols;
}

} // namespace

TEST_CASE("profile file round trip", "[profile]")
{
    Profile::Profile profile = {};
    profile.header.image_base = 0x400000;
    profile.header.dropped = 3;
    profile.records = {Record(1, {0x403010, 0x402004}), Record(2, {0x401000})};
    const std::vector<uint8_t> bytes = Profile::Serialize(profile);

    Profile::Profile parsed;
    REQUIRE(Profile::Parse(bytes.data(), bytes.size(), &parsed));
    CHECK(parsed.header.image_base == 0x400000);
    CHECK(parsed.header.dropped == 3);
    REQUIRE(parsed.records.size() == 2);
    CHECK(parsed.records[0].frames[1] == 0x402004);

    CHECK_FALSE(Profile::Parse(bytes.data(), bytes.size() - 1, &parsed));
    CHECK_FALSE(Profile::Parse(bytes.data(), 10, &parsed));
    std::vector<uint8_t> bad = bytes;
    bad[0] = 'X';
    CHECK_FALSE(Profile::Parse(bad.data(), bad.size(), &parsed));
}

TEST_CASE("profile table symbolizer picks the last start at or below", "[profile]")
{
    const Profile::TableSymbolizer symbols = Symbols();
    CHECK(symbols.Name(0x1000) == "main");
    CHECK(symbols.Name(0x1fff) == "main");
    CHECK(symbols.Name(0x2000) == "work");
    CHECK(symbols.Name(0x9000) == "leaf");
    CHECK(symbols.Name(0x10) == "0x10");
}

TEST_CASE("profile aggregate counts self and inclusive once per sample", "[profile]")
{
    Profile::Profile profile = {};
    profile.header.image_base = 0x400000;
    // Two samples in leaf under work under main, one in work; a recursive stack counts main once.
    profile.records = {Record(1, {0x403010, 0x402010, 0x401010}),
                       Record(2, {0x403020, 0x402010, 0x401010}),
                       Record(3, {0x402030, 0x401010}),
                       Record(4, {0x401020, 0x401030, 0x401040})};
    const std::vector<Profile::Entry> entries = Profile::Aggregate(profile, Symbols());
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].name == "leaf");
    CHECK(entries[0].self == 2);
    CHECK(entries[0].inclusive == 2);
    CHECK(entries[1].name == "main");
    CHECK(entries[1].self == 1);
    CHECK(entries[1].inclusive == 4);
    CHECK(entries[2].name == "work");
    CHECK(entries[2].self == 1);
    CHECK(entries[2].inclusive == 3);
}

TEST_CASE("profile caller addresses are looked up one byte below the return address", "[profile]")
{
    Profile::Profile profile = {};
    profile.header.image_base = 0;
    // The call is the last instruction of work, so the return address is the next function's start.
    profile.records = {Record(1, {0x3000, 0x3000})};
    const std::vector<Profile::Entry> entries = Profile::Aggregate(profile, Symbols());
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].name == "leaf");
    CHECK(entries[1].name == "work");
}

TEST_CASE("profile tree and stacks text", "[profile]")
{
    Profile::Profile profile = {};
    profile.header.image_base = 0x400000;
    profile.records = {Record(1, {0x403010, 0x402010, 0x401010}),
                       Record(2, {0x403010, 0x402010, 0x401010}),
                       Record(3, {0x401020})};
    const std::string tree = Profile::FormatTree(profile, Symbols(), 0.0, 8);
    CHECK(tree.find("100.0% (all samples)\n  100.0% main\n     66.7% work\n       66.7% leaf\n") !=
          std::string::npos);
    CHECK(Profile::FormatTree(profile, Symbols(), 50.0, 8).find("33.3%") == std::string::npos);
    const std::string stacks = Profile::FormatStacks(profile);
    CHECK(stacks.find("fprof-base 400000\n") == 0);
    CHECK(stacks.find("fprof-stack 2 403010 402010 401010\n") != std::string::npos);
    CHECK(stacks.find("fprof-stack 1 401020\n") != std::string::npos);
}
