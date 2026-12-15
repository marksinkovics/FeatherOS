#ifndef FEATHEROS_NETWORK_E1000E_RINGS_H
#define FEATHEROS_NETWORK_E1000E_RINGS_H

#include "kernel/network/e1000e/registers.h"

#include <stdint.h>

namespace FeatherOS::Network::E1000e
{

constexpr uint32_t BufferSize = 2048;
// Ring lengths must be multiples of 128 bytes: 8 descriptors.
constexpr uint32_t RingAlignment = 8;
constexpr uint32_t MinimumRingSize = 16;
constexpr uint32_t MaximumRingSize = 256;

// Descriptor i owns the buffer at buffer_physical + i * BufferSize. The device owns the
// descriptors from the head register up to, not including, the tail register; one always stays
// with the driver so a full ring is not mistaken for an empty one.
class ReceiveRing
{
public:
    bool Attach(volatile ReceiveDescriptor* descriptors, uint32_t count, uint64_t buffer_physical);
    // Gives every descriptor but one to the device; the returned tail goes to RDT with head 0.
    uint32_t Fill();
    // The next descriptor the device finished. length is 0 for a frame that must be dropped
    // (receive errors, no end of packet, or a length outside the buffer). Every taken descriptor
    // goes back with Give before the next Take.
    bool Take(uint32_t* index, uint32_t* length);
    // Returns the new tail for RDT.
    uint32_t Give();
    uint32_t Count() const;

private:
    volatile ReceiveDescriptor* descriptors_ = nullptr;
    uint64_t buffer_physical_ = 0;
    uint32_t count_ = 0;
    uint32_t next_ = 0;
    bool taken_ = false;
};

class TransmitRing
{
public:
    bool Attach(volatile TransmitDescriptor* descriptors, uint32_t count, uint64_t buffer_physical);
    // Forgets everything in flight; the device's head and tail go back to 0.
    void Reset();
    // Frees, oldest first, the descriptors the device has sent.
    void Reclaim();
    // The slot whose buffer the next frame goes into; false while the ring is full.
    bool Next(uint32_t* index) const;
    // Hands the slot from Next to the device; returns the new tail for TDT, or false for a length
    // that is 0 or larger than a buffer.
    bool Post(uint32_t length, uint32_t* tail);
    uint32_t InFlight() const;
    uint32_t Count() const;

private:
    volatile TransmitDescriptor* descriptors_ = nullptr;
    uint64_t buffer_physical_ = 0;
    uint32_t count_ = 0;
    uint32_t tail_ = 0;
    uint32_t oldest_ = 0;
    uint32_t in_flight_ = 0;
};

} // namespace FeatherOS::Network::E1000e

#endif
