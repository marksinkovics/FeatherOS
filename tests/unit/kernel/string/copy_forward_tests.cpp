#include <catch2/catch_test_macros.hpp>

#include "kernel/string/copy_forward.h"

#include <vector>

using FeatherOS::String::CopyForward;

TEST_CASE("CopyForward copies exactly the bytes asked for at every alignment")
{
    std::vector<uint8_t> source(96);
    for (size_t index = 0; index < source.size(); ++index)
    {
        source[index] = static_cast<uint8_t>(index * 7 + 1);
    }
    for (size_t from = 0; from < 12; ++from)
    {
        for (size_t to = 0; to < 12; ++to)
        {
            for (size_t length = 0; length < 40; ++length)
            {
                std::vector<uint8_t> destination(96, 0xEE);
                CopyForward(destination.data() + to, source.data() + from, length);
                for (size_t index = 0; index < destination.size(); ++index)
                {
                    const bool inside = index >= to && index < to + length;
                    REQUIRE(destination[index] == (inside ? source[from + index - to] : 0xEE));
                }
            }
        }
    }
}

TEST_CASE("CopyForward moves overlapping bytes down at every distance and alignment")
{
    for (size_t distance = 0; distance < 20; ++distance)
    {
        for (size_t to = 0; to < 12; ++to)
        {
            for (size_t length = 0; length < 60; ++length)
            {
                std::vector<uint8_t> bytes(96);
                for (size_t index = 0; index < bytes.size(); ++index)
                {
                    bytes[index] = static_cast<uint8_t>(index * 7 + 1);
                }
                std::vector<uint8_t> expected = bytes;
                for (size_t index = 0; index < length; ++index)
                {
                    expected[to + index] = bytes[to + distance + index];
                }
                CopyForward(bytes.data() + to, bytes.data() + to + distance, length);
                REQUIRE(bytes == expected);
            }
        }
    }
}
