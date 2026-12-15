#include "rings.h"

#include "kernel/memory/dma.h"

namespace FeatherOS::Network::E1000e
{
namespace
{

bool ValidRing(const volatile void* descriptors, uint32_t count, uint64_t buffer_physical)
{
    return descriptors != nullptr && count >= MinimumRingSize && count <= MaximumRingSize &&
           count % RingAlignment == 0 &&
           buffer_physical <= UINT64_MAX - static_cast<uint64_t>(count) * BufferSize;
}

} // namespace

bool ReceiveRing::Attach(volatile ReceiveDescriptor* descriptors, uint32_t count,
                         uint64_t buffer_physical)
{
    if (!ValidRing(descriptors, count, buffer_physical))
    {
        return false;
    }
    descriptors_ = descriptors;
    count_ = count;
    buffer_physical_ = buffer_physical;
    next_ = 0;
    taken_ = false;
    return true;
}

uint32_t ReceiveRing::Fill()
{
    for (uint32_t index = 0; index < count_; ++index)
    {
        volatile ReceiveDescriptor& descriptor = descriptors_[index];
        descriptor.address = buffer_physical_ + static_cast<uint64_t>(index) * BufferSize;
        descriptor.length = 0;
        descriptor.status = 0;
        descriptor.errors = 0;
    }
    next_ = 0;
    taken_ = false;
    Memory::Dma::ProducerBarrier();
    return count_ - 1;
}

bool ReceiveRing::Take(uint32_t* index, uint32_t* length)
{
    if (count_ == 0 || taken_ || (descriptors_[next_].status & DescriptorDone) == 0)
    {
        return false;
    }
    Memory::Dma::ConsumerBarrier();
    const volatile ReceiveDescriptor& descriptor = descriptors_[next_];
    const uint32_t received = descriptor.length;
    const bool whole = (descriptor.status & ReceiveEndOfPacket) != 0 &&
                       (descriptor.errors & ReceiveFrameErrors) == 0;
    *index = next_;
    *length = whole && received > 0 && received <= BufferSize ? received : 0;
    taken_ = true;
    return true;
}

uint32_t ReceiveRing::Give()
{
    if (!taken_)
    {
        return (next_ + count_ - 1) % count_;
    }
    volatile ReceiveDescriptor& descriptor = descriptors_[next_];
    // The device may have written anything into the descriptor, the address included.
    descriptor.address = buffer_physical_ + static_cast<uint64_t>(next_) * BufferSize;
    descriptor.length = 0;
    descriptor.status = 0;
    descriptor.errors = 0;
    const uint32_t tail = next_;
    next_ = (next_ + 1) % count_;
    taken_ = false;
    Memory::Dma::ProducerBarrier();
    return tail;
}

uint32_t ReceiveRing::Count() const
{
    return count_;
}

bool TransmitRing::Attach(volatile TransmitDescriptor* descriptors, uint32_t count,
                          uint64_t buffer_physical)
{
    if (!ValidRing(descriptors, count, buffer_physical))
    {
        return false;
    }
    descriptors_ = descriptors;
    count_ = count;
    buffer_physical_ = buffer_physical;
    Reset();
    return true;
}

void TransmitRing::Reset()
{
    for (uint32_t index = 0; index < count_; ++index)
    {
        volatile TransmitDescriptor& descriptor = descriptors_[index];
        descriptor.address = buffer_physical_ + static_cast<uint64_t>(index) * BufferSize;
        descriptor.length = 0;
        descriptor.command = 0;
        descriptor.status = 0;
    }
    tail_ = 0;
    oldest_ = 0;
    in_flight_ = 0;
}

void TransmitRing::Reclaim()
{
    while (in_flight_ > 0 && (descriptors_[oldest_].status & DescriptorDone) != 0)
    {
        descriptors_[oldest_].status = 0;
        oldest_ = (oldest_ + 1) % count_;
        --in_flight_;
    }
}

bool TransmitRing::Next(uint32_t* index) const
{
    if (count_ == 0 || in_flight_ >= count_ - 1)
    {
        return false;
    }
    *index = tail_;
    return true;
}

bool TransmitRing::Post(uint32_t length, uint32_t* tail)
{
    if (count_ == 0 || in_flight_ >= count_ - 1 || length == 0 || length > BufferSize)
    {
        return false;
    }
    volatile TransmitDescriptor& descriptor = descriptors_[tail_];
    descriptor.address = buffer_physical_ + static_cast<uint64_t>(tail_) * BufferSize;
    descriptor.length = static_cast<uint16_t>(length);
    descriptor.checksum_offset = 0;
    descriptor.checksum_start = 0;
    descriptor.special = 0;
    descriptor.status = 0;
    descriptor.command = TransmitEndOfPacket | TransmitInsertCrc | TransmitReportStatus;
    tail_ = (tail_ + 1) % count_;
    ++in_flight_;
    Memory::Dma::ProducerBarrier();
    *tail = tail_;
    return true;
}

uint32_t TransmitRing::InFlight() const
{
    return in_flight_;
}

uint32_t TransmitRing::Count() const
{
    return count_;
}

} // namespace FeatherOS::Network::E1000e
