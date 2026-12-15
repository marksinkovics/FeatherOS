#include <catch2/catch_test_macros.hpp>

#include "kernel/virtio/virtqueue.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>

using FeatherOS::Virtio::Virtqueue;

namespace
{

constexpr uint16_t Size = 8;
constexpr uint64_t Physical = 0x100000;

struct Descriptor
{
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};

// Plays the device: reads what the driver published and returns chains through the used ring.
struct FakeDevice
{
    explicit FakeDevice(Virtqueue& queue)
        : bytes(Virtqueue::MemoryBytes(Size)),
          memory(static_cast<uint8_t*>(std::aligned_alloc(4096, (bytes + 4095) & ~4095U)))
    {
        std::memset(memory, 0, bytes);
        REQUIRE(queue.Attach(memory, Physical, bytes, Size));
        used = memory + (queue.UsedAddress() - Physical);
        available = memory + (queue.AvailableAddress() - Physical);
    }
    ~FakeDevice() { std::free(memory); }
    FakeDevice(const FakeDevice&) = delete;
    FakeDevice& operator=(const FakeDevice&) = delete;

    Descriptor At(uint16_t index) const
    {
        Descriptor descriptor;
        std::memcpy(&descriptor, memory + index * sizeof(Descriptor), sizeof(descriptor));
        return descriptor;
    }
    uint16_t AvailableIndex() const
    {
        uint16_t value;
        std::memcpy(&value, available + 2, 2);
        return value;
    }
    uint16_t AvailableEntry(uint16_t slot) const
    {
        uint16_t value;
        std::memcpy(&value, available + 4 + 2 * (slot % Size), 2);
        return value;
    }
    void Return(uint32_t id, uint32_t length)
    {
        std::memcpy(used + 4 + 8 * (used_index % Size), &id, 4);
        std::memcpy(used + 8 + 8 * (used_index % Size), &length, 4);
        ++used_index;
        std::memcpy(used + 2, &used_index, 2);
    }

    uint32_t bytes;
    uint8_t* memory;
    uint8_t* used = nullptr;
    uint8_t* available = nullptr;
    uint16_t used_index = 0;
};

} // namespace

TEST_CASE("virtqueue: a chain links its descriptors in order with the right flags", "[virtio]")
{
    auto queue = std::make_unique<Virtqueue>();
    FakeDevice device(*queue);
    const Virtqueue::Segment segments[] = {
        {0x1000, 4, false}, {0x2000, 1920, false}, {0x3000, 8, true}};
    uint16_t head = 0xFFFF;
    REQUIRE(queue->PostChain(segments, 3, &head));
    CHECK(device.AvailableIndex() == 1);
    CHECK(device.AvailableEntry(0) == head);
    Descriptor descriptor = device.At(head);
    CHECK(descriptor.address == 0x1000);
    CHECK(descriptor.flags == 1);
    descriptor = device.At(descriptor.next);
    CHECK(descriptor.length == 1920);
    CHECK(descriptor.flags == 1);
    descriptor = device.At(descriptor.next);
    CHECK(descriptor.address == 0x3000);
    CHECK(descriptor.flags == 2);
    CHECK(queue->FreeDescriptors() == Size - 3);
}

TEST_CASE("virtqueue: chains run out, come back and are reused", "[virtio]")
{
    auto queue = std::make_unique<Virtqueue>();
    FakeDevice device(*queue);
    const Virtqueue::Segment segments[] = {{0x1000, 4, false}, {0x2000, 8, true}};
    std::set<uint16_t> heads;
    for (int chain = 0; chain < Size / 2; ++chain)
    {
        uint16_t head;
        REQUIRE(queue->PostChain(segments, 2, &head));
        heads.insert(head);
    }
    CHECK(heads.size() == Size / 2);
    uint16_t head;
    CHECK_FALSE(queue->PostChain(segments, 1, &head));
    CHECK(device.AvailableIndex() == Size / 2);

    for (int round = 0; round < 5; ++round)
    {
        const uint16_t returned = device.AvailableEntry(static_cast<uint16_t>(round));
        device.Return(returned, 8);
        uint32_t length = 0;
        REQUIRE(queue->PopUsedChain(&head, &length));
        CHECK(head == returned);
        CHECK(length == 8);
        CHECK(queue->FreeDescriptors() == 2);
        REQUIRE(queue->PostChain(segments, 2, &head));
        CHECK(queue->FreeDescriptors() == 0);
    }
}

TEST_CASE("virtqueue: used ids that are out of range or not heads are skipped", "[virtio]")
{
    auto queue = std::make_unique<Virtqueue>();
    FakeDevice device(*queue);
    const Virtqueue::Segment segments[] = {{0x1000, 4, false}, {0x2000, 8, true}};
    uint16_t head;
    REQUIRE(queue->PostChain(segments, 2, &head));
    const Descriptor first = device.At(head);
    device.Return(Size, 0);
    device.Return(0xFFFFFFFF, 0);
    device.Return(first.next, 0);
    uint32_t length;
    uint16_t popped;
    CHECK_FALSE(queue->PopUsedChain(&popped, &length));
    CHECK(queue->FreeDescriptors() == Size - 2);
    device.Return(head, 3);
    REQUIRE(queue->PopUsedChain(&popped, &length));
    CHECK(popped == head);
    device.Return(head, 3);
    CHECK_FALSE(queue->PopUsedChain(&popped, &length));
    CHECK(queue->FreeDescriptors() == Size);
}

TEST_CASE("virtqueue: bad chain lengths and sizes are refused", "[virtio]")
{
    auto queue = std::make_unique<Virtqueue>();
    FakeDevice device(*queue);
    Virtqueue::Segment segments[Virtqueue::MaximumChain + 1] = {};
    uint16_t head;
    CHECK_FALSE(queue->PostChain(segments, 0, &head));
    CHECK_FALSE(queue->PostChain(segments, Size + 1, &head));
    CHECK(device.AvailableIndex() == 0);
    Virtqueue other;
    uint8_t small[64] = {};
    CHECK_FALSE(other.Attach(small, 0, sizeof(small), Size));
    CHECK_FALSE(other.Attach(small, 0, sizeof(small), 3));
}
