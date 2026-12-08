#include <catch2/catch_test_macros.hpp>

#include "libc/message_control.h"

#include <algorithm>
#include <string>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{

namespace LibC = FeatherOS::LibC;
using LibC::RightsStatus;

// One control message as bytes: the LP64 struct cmsghdr, then the data, padded to 8 bytes.
std::vector<uint8_t> Message(int level, int type, const std::vector<int32_t>& numbers,
                             size_t declared_length = 0)
{
    const size_t data = numbers.size() * sizeof(int32_t);
    const size_t length = declared_length != 0 ? declared_length : LibC::ControlLength(data);
    std::vector<uint8_t> bytes(LibC::ControlSpace(data), 0);
    std::memcpy(bytes.data(), &length, sizeof(length));
    std::memcpy(bytes.data() + 8, &level, sizeof(level));
    std::memcpy(bytes.data() + 12, &type, sizeof(type));
    std::memcpy(bytes.data() + 16, numbers.data(), data);
    return bytes;
}

std::vector<uint8_t> Rights(const std::vector<int32_t>& numbers)
{
    return Message(1, 1, numbers);
}

RightsStatus Find(const std::vector<uint8_t>& bytes, std::vector<int32_t>* numbers = nullptr,
                  size_t length = SIZE_MAX)
{
    int32_t found[LibC::MaximumRights] = {};
    uint32_t count = 99;
    const RightsStatus status = LibC::FindRights(
        bytes.data(), length == SIZE_MAX ? bytes.size() : length, found, &count);
    if (numbers != nullptr)
    {
        numbers->assign(found, found + count);
    }
    return status;
}

} // namespace

TEST_CASE("control arithmetic matches the LP64 CMSG macros", "[message_control]")
{
    static_assert(LibC::ControlHeaderSize == 16);
    REQUIRE(LibC::ControlAlign(0) == 0);
    REQUIRE(LibC::ControlAlign(1) == 8);
    REQUIRE(LibC::ControlAlign(8) == 8);
    REQUIRE(LibC::ControlAlign(13) == 16);
    REQUIRE(LibC::ControlLength(0) == 16);
    REQUIRE(LibC::ControlLength(4) == 20);
    REQUIRE(LibC::ControlLength(32) == 48);
    REQUIRE(LibC::ControlSpace(0) == 16);
    REQUIRE(LibC::ControlSpace(4) == 24);
    REQUIRE(LibC::ControlSpace(8) == 24);
    REQUIRE(LibC::ControlSpace(12) == 32);
    REQUIRE(LibC::ControlSpace(32) == 48);
}

TEST_CASE("one SCM_RIGHTS message gives its descriptors", "[message_control]")
{
    std::vector<int32_t> numbers;
    REQUIRE(Find(Rights({7}), &numbers) == RightsStatus::Found);
    REQUIRE(numbers == std::vector<int32_t>{7});
    REQUIRE(Find(Rights({3, 9, 4, 5, 6, 7, 8, 12}), &numbers) == RightsStatus::Found);
    REQUIRE(numbers == std::vector<int32_t>{3, 9, 4, 5, 6, 7, 8, 12});
    // No descriptors is a message with none.
    REQUIRE(Find(Rights({}), &numbers) == RightsStatus::Found);
    REQUIRE(numbers.empty());
}

TEST_CASE("empty, short and padded control buffers", "[message_control]")
{
    int32_t found[LibC::MaximumRights];
    uint32_t count = 5;
    REQUIRE(LibC::FindRights(nullptr, 0, found, &count) == RightsStatus::None);
    REQUIRE(count == 0);
    const auto bytes = Rights({1});
    REQUIRE(LibC::FindRights(bytes.data(), 0, found, &count) == RightsStatus::None);
    // Less than a header ends the scan, as CMSG_NXTHDR does.
    REQUIRE(Find(bytes, nullptr, 15) == RightsStatus::None);
    // The data's padding after the message is not a message, nor are bytes that cannot hold a
    // header.
    auto padded = bytes;
    padded.resize(bytes.size() + 8, 0);
    REQUIRE(Find(padded) == RightsStatus::Found);
}

TEST_CASE("malformed or unsupported control data is refused", "[message_control]")
{
    // A length below the header, or past the buffer.
    REQUIRE(Find(Message(1, 1, {1}, 8)) == RightsStatus::Invalid);
    REQUIRE(Find(Message(1, 1, {1}, 0x1000)) == RightsStatus::Invalid);
    REQUIRE(Find(Rights({1, 2}), nullptr, 20) == RightsStatus::Invalid);
    // Data that is not a whole number of descriptors.
    REQUIRE(Find(Message(1, 1, {1, 2}, 21)) == RightsStatus::Invalid);
    // Another level or type.
    REQUIRE(Find(Message(0, 1, {1})) == RightsStatus::Invalid);
    REQUIRE(Find(Message(1, 2, {1})) == RightsStatus::Invalid);
    // Over the maximum.
    REQUIRE(Find(Rights({1, 2, 3, 4, 5, 6, 7, 8, 9})) == RightsStatus::Invalid);
    // A second SCM_RIGHTS, or any other message after the first.
    auto two = Rights({1});
    const auto second = Rights({2});
    two.insert(two.end(), second.begin(), second.end());
    REQUIRE(Find(two) == RightsStatus::Invalid);
    auto other = Rights({1});
    const auto credentials = Message(1, 2, {});
    other.insert(other.end(), credentials.begin(), credentials.end());
    REQUIRE(Find(other) == RightsStatus::Invalid);
    // A zero-length header after the message, as a buffer with room to spare gives.
    auto spare = Rights({1});
    spare.resize(spare.size() + 16, 0);
    REQUIRE(Find(spare) == RightsStatus::Invalid);
}

TEST_CASE("a received message is built to fit the buffer that was given", "[message_control]")
{
    REQUIRE(LibC::RightsCapacity(0) == 0);
    REQUIRE(LibC::RightsCapacity(15) == 0);
    REQUIRE(LibC::RightsCapacity(16) == 0);
    REQUIRE(LibC::RightsCapacity(19) == 0);
    REQUIRE(LibC::RightsCapacity(20) == 1);
    REQUIRE(LibC::RightsCapacity(LibC::ControlSpace(8)) == 2);
    REQUIRE(LibC::RightsCapacity(LibC::ControlSpace(32)) == 8);
    REQUIRE(LibC::RightsCapacity(4096) == LibC::MaximumRights);

}

TEST_CASE("BuildRights never writes past the buffer and reports at most its length",
          "[message_control]")
{
    const int32_t numbers[LibC::MaximumRights] = {10, 11, 12, 13, 14, 15, 16, 17};
    for (uint32_t count = 1; count <= LibC::MaximumRights; ++count)
    {
        const size_t data = count * sizeof(int32_t);
        for (size_t length = 0; length <= LibC::ControlSpace(32) + 8; ++length)
        {
            if (LibC::RightsCapacity(length) < count)
            {
                continue;
            }
            // The buffer is exactly `length` bytes, between guard bytes.
            std::vector<uint8_t> memory(length + 16, 0xAA);
            const size_t used = LibC::BuildRights(memory.data() + 8, length, numbers, count);
            REQUIRE(used == std::min(length, LibC::ControlSpace(data)));
            REQUIRE(used >= LibC::ControlLength(data));
            for (size_t index = 0; index < 8; ++index)
            {
                REQUIRE(memory[index] == 0xAA);
            }
            for (size_t index = 8 + used; index < memory.size(); ++index)
            {
                REQUIRE(memory[index] == 0xAA);
            }
            // The result parses back to the same descriptors, as a program walking it would.
            std::vector<int32_t> found;
            const std::vector<uint8_t> built(memory.begin() + 8, memory.begin() + 8 + used);
            REQUIRE(Find(built, &found) == RightsStatus::Found);
            REQUIRE(found == std::vector<int32_t>(numbers, numbers + count));
            size_t next = 0;
            REQUIRE_FALSE(LibC::NextControl(built.data(), built.size(), 0, &next));
        }
    }
}

TEST_CASE("every control length from 0 to past CMSG_SPACE(32) gives a sane capacity",
          "[message_control]")
{
    for (size_t length = 0; length <= LibC::ControlSpace(32) + 8; ++length)
    {
        const uint32_t capacity = LibC::RightsCapacity(length);
        REQUIRE(capacity <= LibC::MaximumRights);
        // What the capacity promises fits: the message without its padding.
        REQUIRE((capacity == 0 || LibC::ControlLength(capacity * sizeof(int32_t)) <= length));
    }
}

TEST_CASE("NextControl walks messages and refuses hostile lengths", "[message_control]")
{
    auto two = Rights({1});
    const auto second = Message(1, 2, {5, 6});
    two.insert(two.end(), second.begin(), second.end());
    size_t next = 0;
    REQUIRE(LibC::NextControl(two.data(), two.size(), 0, &next));
    REQUIRE(next == 24);
    REQUIRE_FALSE(LibC::NextControl(two.data(), two.size(), next, &next));
    // A header that does not fit, an offset outside, and no buffer.
    REQUIRE_FALSE(LibC::NextControl(two.data(), two.size(), two.size(), &next));
    REQUIRE_FALSE(LibC::NextControl(two.data(), two.size(), two.size() + 5, &next));
    REQUIRE_FALSE(LibC::NextControl(nullptr, 0, 0, &next));
    // A length near SIZE_MAX would wrap CMSG_ALIGN to a small step.
    for (const size_t hostile : {SIZE_MAX, SIZE_MAX - 1, SIZE_MAX - 7, SIZE_MAX - 8, SIZE_MAX / 2,
                                 size_t{15}, size_t{0}})
    {
        auto bytes = two;
        std::memcpy(bytes.data(), &hostile, sizeof(hostile));
        REQUIRE_FALSE(LibC::NextControl(bytes.data(), bytes.size(), 0, &next));
    }
    // The same in the second message of the chain.
    for (const size_t hostile : {SIZE_MAX, SIZE_MAX - 7, SIZE_MAX / 2})
    {
        auto bytes = two;
        std::memcpy(bytes.data() + 24, &hostile, sizeof(hostile));
        REQUIRE_FALSE(LibC::NextControl(bytes.data(), bytes.size(), 0, &next));
    }
    // A zero-length next header is found, as CMSG_NXTHDR finds it; its reader sees the length.
    auto zero = Rights({1});
    zero.resize(zero.size() + 16, 0);
    REQUIRE(LibC::NextControl(zero.data(), zero.size(), 0, &next));
}

TEST_CASE("vector lengths are summed without wrapping", "[message_control]")
{
    char a[4];
    LibC::Vector vectors[3] = {{a, 100}, {a, SIZE_MAX - 99}, {a, 0}};
    size_t total = 7;
    size_t non_empty = 0;
    // 100 + (SIZE_MAX - 99) wraps to SIZE_MAX + 1 = 0 in a naive sum.
    REQUIRE_FALSE(LibC::TotalLength(vectors, 3, 1048576, &total, &non_empty));
    REQUIRE_FALSE(LibC::TotalLength(vectors, 3, SIZE_MAX, &total, &non_empty));
    REQUIRE(total == 7);
    LibC::Vector wrap[2] = {{a, SIZE_MAX}, {a, 2}};
    REQUIRE_FALSE(LibC::TotalLength(wrap, 2, SIZE_MAX, &total));
    LibC::Vector small[4] = {{a, 3}, {a, 0}, {a, 4}, {a, 5}};
    REQUIRE(LibC::TotalLength(small, 4, 12, &total, &non_empty));
    REQUIRE(total == 12);
    REQUIRE(non_empty == 3);
    REQUIRE_FALSE(LibC::TotalLength(small, 4, 11, &total));
    REQUIRE(LibC::TotalLength(small, 0, 0, &total, &non_empty));
    REQUIRE((total == 0 && non_empty == 0));
}

TEST_CASE("vectors gather in order", "[message_control]")
{
    char first[] = "ab";
    char second[] = "";
    char third[] = "cde";
    const LibC::Vector vectors[3] = {{first, 2}, {second, 0}, {third, 3}};
    char out[6] = {};
    LibC::GatherVectors(vectors, 3, out);
    REQUIRE(std::string(out, 5) == "abcde");
}
