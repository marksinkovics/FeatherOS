#include "user/graphics/deflate.h"
#include "user/graphics/inflate.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

namespace
{

using FeatherOS::Graphics::Adler32;
using FeatherOS::Graphics::ByteSink;
using FeatherOS::Graphics::Deflater;
using FeatherOS::TestSupport::ReferenceAdler32;
using FeatherOS::TestSupport::ZlibDecode;
using Bytes = std::vector<uint8_t>;

class Collect final : public ByteSink
{
public:
    bool Write(const uint8_t* data, size_t count) override
    {
        ++writes;
        if (writes > accepted)
        {
            return false;
        }
        bytes.insert(bytes.end(), data, data + count);
        return true;
    }

    Bytes bytes;
    size_t writes = 0;
    size_t accepted = SIZE_MAX;
};

Bytes Deflate(const Bytes& input, size_t step)
{
    Collect sink;
    Deflater deflater(&sink);
    for (size_t offset = 0; offset < input.size(); offset += step)
    {
        REQUIRE(deflater.Feed(input.data() + offset, std::min(step, input.size() - offset)));
    }
    REQUIRE(deflater.Finish());
    CHECK(deflater.LongestChain() <= Deflater::ChainLimit);
    return sink.bytes;
}

void CheckRoundTrip(const Bytes& input, size_t step)
{
    Bytes out;
    REQUIRE(ZlibDecode(Deflate(input, step), out));
    CHECK(out == input);
}

} // namespace

// The expected bytes are zlib 1.2.12's raw deflate (level 3, Z_RLE, flush(Z_BLOCK), flush()),
// which splits the stream into the same two fixed blocks, inside our header and the Adler-32.
TEST_CASE("deflate: fixed vectors", "[graphics][deflate]")
{
    CHECK(Deflate({}, 1) == Bytes{0x78, 0x5E, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01});
    CHECK(Deflate(Bytes(1000, 'a'), 1000) == Bytes{0x78, 0x5E, 0x4A, 0x1C, 0x05, 0xA3, 0x60, 0x14,
                                                   0x0C, 0x7B, 0x00, 0x18, 0x00, 0xF9, 0xD8, 0x7A,
                                                   0xF8});
}

TEST_CASE("deflate: Adler-32 chains and matches the definition", "[graphics][deflate]")
{
    const Bytes input(100000, 0xFF);
    CHECK(Adler32(input.data(), input.size()) == ReferenceAdler32(input));
    CHECK(Adler32(input.data() + 7000, input.size() - 7000, Adler32(input.data(), 7000)) ==
          ReferenceAdler32(input));
}

// Each length and distance the format has, and matches that reach across Feeds and window slides.
TEST_CASE("deflate: every match length and distance round-trips", "[graphics][deflate]")
{
    std::mt19937 random(1);
    Bytes input(70000);
    for (uint8_t& byte : input)
    {
        byte = static_cast<uint8_t>(random());
    }
    const auto repeat = [&input](size_t distance, size_t length)
    {
        for (size_t index = 0; index < length; ++index)
        {
            input.push_back(input[input.size() - distance]);
        }
    };
    for (size_t length = Deflater::MinMatch; length <= Deflater::MaxMatch + 3; ++length)
    {
        repeat(600 + length, length);
        input.push_back(static_cast<uint8_t>(random()));
    }
    for (size_t distance = 1; distance <= Deflater::Window; distance += 1 + distance / 40)
    {
        repeat(distance, 20);
        input.push_back(static_cast<uint8_t>(random()));
    }
    repeat(Deflater::Window, 300);
    for (const size_t step : {input.size(), size_t{1}, size_t{2}, size_t{4097}, size_t{65536}})
    {
        CAPTURE(step);
        CheckRoundTrip(input, step);
    }
}

TEST_CASE("deflate: colliding data does not search past the chain limit", "[graphics][deflate]")
{
    std::mt19937 random(2);
    Bytes input(200000);
    for (uint8_t& byte : input)
    {
        byte = static_cast<uint8_t>(random() % 3);
    }
    Collect sink;
    Deflater deflater(&sink);
    REQUIRE(deflater.Feed(input.data(), input.size()));
    REQUIRE(deflater.Finish());
    CHECK(deflater.LongestChain() == Deflater::ChainLimit);
    CHECK(sink.bytes.size() < input.size() / 2);
    Bytes out;
    REQUIRE(ZlibDecode(sink.bytes, out));
    CHECK(out == input);
}

TEST_CASE("deflate: nothing more is written after the sink fails", "[graphics][deflate]")
{
    const Bytes input(40000, 0x5A);
    Collect sink;
    sink.accepted = 0;
    Deflater deflater(&sink);
    CHECK_FALSE(deflater.Feed(input.data(), input.size()));
    CHECK_FALSE(deflater.Feed(input.data(), input.size()));
    CHECK_FALSE(deflater.Finish());
    CHECK(sink.writes == 1);
}
