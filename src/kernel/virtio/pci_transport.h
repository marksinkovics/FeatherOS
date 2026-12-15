#ifndef FEATHEROS_VIRTIO_PCI_TRANSPORT_H
#define FEATHEROS_VIRTIO_PCI_TRANSPORT_H

#include "kernel/pci/pci.h"
#include "kernel/virtio/virtqueue.h"

#include <stdint.h>

namespace FeatherOS::Virtio
{

constexpr uint16_t PciVendor = 0x1AF4;
constexpr uint16_t ModernDeviceBase = 0x1040;
constexpr uint64_t FeatureVersion1 = 1ULL << 32;

// The virtio 1.0 PCI transport: common, notify, ISR and device configuration found through
// vendor capabilities, in memory BARs. Shared by both architectures.
class PciTransport
{
public:
    // Maps the capabilities' BARs and enables memory space and bus mastering.
    bool Initialize(Pci::ConfigSpace& config, const Pci::Function& function);
    // Resets the device and accepts the offered features within wanted; VERSION_1 is required.
    bool Negotiate(uint64_t wanted);
    // Stops the device's DMA; its queues are forgotten.
    void Reset();
    uint16_t QueueCount();
    // The device's maximum, or 0 when the queue does not exist.
    uint16_t MaximumQueueSize(uint16_t queue);
    bool SetQueue(uint16_t queue, const Virtqueue& virtqueue);
    void Start();
    void Notify(uint16_t queue);
    uint8_t Status();
    uint32_t ReadDeviceConfig32(uint32_t offset);

private:
    struct Region
    {
        uintptr_t base = 0;
        uint32_t length = 0;
    };

    bool MapRegion(Pci::ConfigSpace& config, const Pci::Function& function, uint8_t bar,
                   uint32_t offset, uint32_t length, Region* region);
    void SelectQueue(uint16_t queue);

    Region common;
    Region notify;
    Region isr;
    Region device;
    uint32_t notify_multiplier = 0;
    uintptr_t bar_bases[6] = {};
    uint64_t bar_sizes[6] = {};
};

} // namespace FeatherOS::Virtio

#endif
