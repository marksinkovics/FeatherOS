#ifndef FEATHEROS_VIRTIO_VIRTQUEUE_H
#define FEATHEROS_VIRTIO_VIRTQUEUE_H

#include <stdint.h>

namespace FeatherOS::Virtio
{

// A split virtqueue in the legacy layout: descriptors, the available ring, then the used ring on
// the next page boundary, all physically contiguous. Virtio 1.0 devices accept that layout too.
// A queue uses either Post, one descriptor per buffer under an index the caller picks, or
// PostChain, whose descriptors come from the queue's own free list; never both.
class Virtqueue
{
public:
    static constexpr uint16_t MaximumSize = 256;
    static constexpr uint16_t MaximumChain = 8;

    struct Segment
    {
        uint64_t address;
        uint32_t length;
        bool device_writes;
    };

    static uint32_t MemoryBytes(uint16_t size);
    bool Allocate(uint16_t size, uint64_t hhdm_offset);
    // Uses memory the caller owns, at least MemoryBytes(size) long and page aligned.
    bool Attach(volatile uint8_t* memory, uint64_t physical, uint32_t bytes, uint16_t size);
    // Empties the rings for a device that was reset, keeping the memory.
    void Reset();
    uint16_t Size() const;
    uint64_t DescriptorAddress() const;
    uint64_t AvailableAddress() const;
    uint64_t UsedAddress() const;
    // Asks the device not to interrupt when it returns buffers from this queue.
    void SuppressInterrupts();
    // The caller notifies the device afterwards.
    void Post(uint16_t descriptor, uint64_t address, uint32_t length, bool device_writes);
    bool HasUsed() const;
    bool PopUsed(uint16_t* descriptor, uint32_t* length);
    // Fails without posting when the chain is empty, too long or more than the free descriptors.
    bool PostChain(const Segment* segments, uint16_t count, uint16_t* head);
    // Skips used entries that do not name a posted chain head; false when none is left.
    bool PopUsedChain(uint16_t* head, uint32_t* length);
    uint16_t FreeDescriptors() const;

private:
    static uint32_t UsedOffset(uint16_t size);
    static bool ValidSize(uint16_t size);
    void Publish(uint16_t head);

    volatile uint8_t* memory = nullptr;
    uint64_t physical_address = 0;
    uint32_t used_offset = 0;
    uint32_t memory_size = 0;
    uint16_t size = 0;
    uint16_t next_available = 0;
    uint16_t next_used = 0;
    uint16_t free_head = 0;
    uint16_t free_count = 0;
    uint16_t free_next[MaximumSize] = {};
    // Zero for a descriptor that does not head a posted chain.
    uint16_t chain_length[MaximumSize] = {};
};

} // namespace FeatherOS::Virtio

#endif
