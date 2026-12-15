#include "virtqueue.h"

#include "kernel/memory/page_allocator.h"

#include <atomic>

namespace FeatherOS::Virtio
{
namespace
{

constexpr uint16_t DescriptorNext = 1;
constexpr uint16_t DescriptorDeviceWrite = 2;
constexpr uint16_t AvailableNoInterrupt = 1;

struct __attribute__((packed)) Descriptor
{
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};

struct __attribute__((packed)) UsedElement
{
    uint32_t id;
    uint32_t length;
};

constexpr uint32_t AvailableOffset(uint16_t size)
{
    return sizeof(Descriptor) * size;
}

// The device is QEMU running on the host's CPUs, so ordinary CPU fences order the ring updates
// it sees.
void Fence()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

} // namespace

uint32_t Virtqueue::UsedOffset(uint16_t queue_size)
{
    const uint32_t available_end = AvailableOffset(queue_size) + 6 + 2U * queue_size;
    return (available_end + Memory::PageSize - 1) & ~(Memory::PageSize - 1);
}

uint32_t Virtqueue::MemoryBytes(uint16_t queue_size)
{
    return UsedOffset(queue_size) + 6 + static_cast<uint32_t>(sizeof(UsedElement)) * queue_size;
}

bool Virtqueue::Allocate(uint16_t queue_size, uint64_t hhdm_offset)
{
    if (memory != nullptr || !ValidSize(queue_size))
    {
        return false;
    }
    const uint32_t total = MemoryBytes(queue_size);
    const uint64_t page_count = (total + Memory::PageSize - 1) / Memory::PageSize;
    uint64_t physical;
    if (!Memory::AllocateContiguousPageFrames(page_count, &physical))
    {
        return false;
    }
    if (physical > UINT64_MAX - hhdm_offset || hhdm_offset + physical > UINTPTR_MAX)
    {
        for (uint64_t page = 0; page < page_count; ++page)
        {
            Memory::FreePageFrame(physical + page * Memory::PageSize);
        }
        return false;
    }
    return Attach(
        reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(hhdm_offset + physical)),
        physical, static_cast<uint32_t>(page_count * Memory::PageSize), queue_size);
}

bool Virtqueue::ValidSize(uint16_t queue_size)
{
    return queue_size != 0 && queue_size <= MaximumSize && (queue_size & (queue_size - 1)) == 0;
}

bool Virtqueue::Attach(volatile uint8_t* queue_memory, uint64_t physical, uint32_t bytes,
                       uint16_t queue_size)
{
    if (memory != nullptr || !ValidSize(queue_size) || bytes < MemoryBytes(queue_size))
    {
        return false;
    }
    memory = queue_memory;
    memory_size = bytes;
    physical_address = physical;
    used_offset = UsedOffset(queue_size);
    size = queue_size;
    Reset();
    return true;
}

void Virtqueue::Reset()
{
    for (uint32_t offset = 0; offset < memory_size; ++offset)
    {
        memory[offset] = 0;
    }
    next_available = 0;
    next_used = 0;
    for (uint16_t index = 0; index < size; ++index)
    {
        free_next[index] = static_cast<uint16_t>(index + 1);
        chain_length[index] = 0;
    }
    free_head = 0;
    free_count = size;
}

uint16_t Virtqueue::Size() const
{
    return size;
}

uint64_t Virtqueue::DescriptorAddress() const
{
    return physical_address;
}

uint64_t Virtqueue::AvailableAddress() const
{
    return physical_address + AvailableOffset(size);
}

uint64_t Virtqueue::UsedAddress() const
{
    return physical_address + used_offset;
}

void Virtqueue::SuppressInterrupts()
{
    *reinterpret_cast<volatile uint16_t*>(memory + AvailableOffset(size)) = AvailableNoInterrupt;
}

void Virtqueue::Post(uint16_t descriptor, uint64_t address, uint32_t length, bool device_writes)
{
    auto* descriptors = reinterpret_cast<volatile Descriptor*>(memory);
    descriptors[descriptor].address = address;
    descriptors[descriptor].length = length;
    descriptors[descriptor].flags = device_writes ? DescriptorDeviceWrite : 0;
    descriptors[descriptor].next = 0;
    Publish(descriptor);
}

bool Virtqueue::HasUsed() const
{
    return *reinterpret_cast<volatile uint16_t*>(memory + used_offset + 2) != next_used;
}

bool Virtqueue::PopUsed(uint16_t* descriptor, uint32_t* length)
{
    if (!HasUsed())
    {
        return false;
    }
    // Read the element only after seeing the index that published it.
    Fence();
    const auto* elements = reinterpret_cast<volatile UsedElement*>(memory + used_offset + 4);
    const volatile UsedElement& element = elements[next_used % size];
    *descriptor = static_cast<uint16_t>(element.id);
    *length = element.length;
    ++next_used;
    return true;
}

void Virtqueue::Publish(uint16_t head)
{
    volatile uint8_t* available = memory + AvailableOffset(size);
    auto* ring = reinterpret_cast<volatile uint16_t*>(available + 4);
    ring[next_available % size] = head;
    ++next_available;
    // The device must see the descriptors and ring entry before the index that publishes them.
    Fence();
    *reinterpret_cast<volatile uint16_t*>(available + 2) = next_available;
    Fence();
}

bool Virtqueue::PostChain(const Segment* segments, uint16_t count, uint16_t* head)
{
    if (count == 0 || count > MaximumChain || count > free_count)
    {
        return false;
    }
    uint16_t indices[MaximumChain];
    for (uint16_t index = 0; index < count; ++index)
    {
        indices[index] = free_head;
        free_head = free_next[free_head];
    }
    free_count = static_cast<uint16_t>(free_count - count);
    auto* descriptors = reinterpret_cast<volatile Descriptor*>(memory);
    for (uint16_t index = 0; index < count; ++index)
    {
        const bool last = index + 1 == count;
        volatile Descriptor& descriptor = descriptors[indices[index]];
        descriptor.address = segments[index].address;
        descriptor.length = segments[index].length;
        descriptor.flags =
            static_cast<uint16_t>((segments[index].device_writes ? DescriptorDeviceWrite : 0) |
                                  (last ? 0 : DescriptorNext));
        descriptor.next = last ? 0 : indices[index + 1];
        free_next[indices[index]] = last ? 0 : indices[index + 1];
    }
    chain_length[indices[0]] = count;
    *head = indices[0];
    Publish(indices[0]);
    return true;
}

bool Virtqueue::PopUsedChain(uint16_t* head, uint32_t* length)
{
    uint16_t id;
    uint32_t used_length;
    while (PopUsed(&id, &used_length))
    {
        // The id comes from the device; only a head this queue posted frees descriptors.
        if (id >= size || chain_length[id] == 0)
        {
            continue;
        }
        uint16_t last = id;
        for (uint16_t step = 1; step < chain_length[id]; ++step)
        {
            last = free_next[last];
        }
        free_next[last] = free_head;
        free_head = id;
        free_count = static_cast<uint16_t>(free_count + chain_length[id]);
        chain_length[id] = 0;
        *head = id;
        *length = used_length;
        return true;
    }
    return false;
}

uint16_t Virtqueue::FreeDescriptors() const
{
    return free_count;
}

} // namespace FeatherOS::Virtio
