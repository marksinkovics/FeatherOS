#ifndef FEATHEROS_AUDIO_VIRTIO_SOUND_H
#define FEATHEROS_AUDIO_VIRTIO_SOUND_H

#include "kernel/audio/backend.h"
#include "kernel/audio/format.h"
#include "kernel/memory/dma.h"
#include "kernel/pci/pci.h"
#include "kernel/virtio/pci_transport.h"
#include "kernel/virtio/virtqueue.h"

#include <stdint.h>

namespace FeatherOS::Audio
{

constexpr uint16_t VirtioSoundDeviceType = 25;

// The first output PCM stream of a virtio-sound device, polled: no interrupts are used. Stop
// resets the device, which ends its DMA; the next Submit configures it again.
class VirtioSound final : public Backend
{
public:
    // Null when the function is not a usable virtio-sound device. The object is never freed.
    static VirtioSound* Probe(Pci::ConfigSpace& config, const Pci::Function& function);
    bool Start() override;
    void Stop() override;
    bool Submit(const int16_t* samples) override;
    uint32_t Reclaim() override;
    uint32_t StreamId() const;

private:
    VirtioSound() = default;
    bool Allocate();
    bool Configure();
    bool FindOutputStream();
    bool Control(uint32_t request_bytes, uint32_t response_bytes);
    bool PcmCommand(uint32_t code);

    Virtio::PciTransport transport;
    Virtio::Virtqueue control_queue;
    Virtio::Virtqueue transmit_queue;
    Memory::Dma::Buffer control_memory = {};
    Memory::Dma::Buffer transmit_memory = {};
    uint32_t stream_id = 0;
    bool configured = false;
    uint16_t slot_heads[PeriodCount] = {};
    bool slot_busy[PeriodCount] = {};
};

} // namespace FeatherOS::Audio

#endif
