#include "kernel/display/virtio_gpu_pci.h"

#include "kernel/arch/pci.h"
#include "kernel/display/virtio_gpu.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/pci/pci.h"
#include "kernel/virtio/pci_transport.h"
#include "kernel/virtio/virtqueue.h"

#include <new>

namespace FeatherOS::Display
{
namespace
{

constexpr uint16_t ControlQueue = 0;
constexpr uint16_t QueueSize = 8;
constexpr uint32_t ConfigScanouts = 8;
constexpr uint32_t ResponseOffset = 1024;
// A bound on polls, not on time: the timer may not run yet, and a present in panic cannot sleep.
constexpr uint64_t MaximumPolls = 200000000;

class PciChannel final : public CommandChannel
{
public:
    bool Initialize(Pci::ConfigSpace& config, const Pci::Function& function)
    {
        const uint64_t hhdm = Memory::HhdmOffset();
        if (!transport_.Initialize(config, function) || !transport_.Negotiate(0) ||
            !queue_.Allocate(QueueSize, hhdm) ||
            !Memory::Dma::Allocate(Memory::PageSize, UINT64_MAX, &memory_))
        {
            return false;
        }
        queue_.Reset();
        queue_.SuppressInterrupts();
        if (!transport_.SetQueue(ControlQueue, queue_))
        {
            return false;
        }
        transport_.Start();
        scanouts_ = transport_.ReadDeviceConfig32(ConfigScanouts);
        return true;
    }

    void Stop()
    {
        transport_.Reset();
    }

    bool Execute(const uint8_t* request, uint32_t request_bytes, uint8_t* response,
                 uint32_t response_bytes) override
    {
        if (!healthy_ || request_bytes > ResponseOffset || response_bytes > ResponseOffset)
        {
            return false;
        }
        volatile uint8_t* out = memory_.address;
        for (uint32_t index = 0; index < request_bytes; ++index)
        {
            out[index] = request[index];
        }
        volatile uint8_t* in = memory_.address + ResponseOffset;
        for (uint32_t index = 0; index < response_bytes; ++index)
        {
            in[index] = 0;
        }
        const Virtio::Virtqueue::Segment segments[] = {
            {memory_.physical, request_bytes, false},
            {memory_.physical + ResponseOffset, response_bytes, true}};
        uint16_t head;
        if (!queue_.PostChain(segments, 2, &head))
        {
            healthy_ = false;
            return false;
        }
        transport_.Notify(ControlQueue);
        uint16_t used = 0;
        uint32_t length = 0;
        uint64_t polls = 0;
        while (!queue_.PopUsedChain(&used, &length))
        {
            if (++polls > MaximumPolls)
            {
                healthy_ = false;
                return false;
            }
        }
        if (used != head)
        {
            healthy_ = false;
            return false;
        }
        for (uint32_t index = 0; index < response_bytes; ++index)
        {
            response[index] = in[index];
        }
        return true;
    }

    bool Healthy() const override
    {
        return healthy_;
    }

    uint32_t ScanoutCount() const override
    {
        return scanouts_;
    }

private:
    Virtio::PciTransport transport_;
    Virtio::Virtqueue queue_;
    Memory::Dma::Buffer memory_ = {};
    uint32_t scanouts_ = 0;
    bool healthy_ = true;
};

struct Device
{
    PciChannel channel;
    alignas(VirtioGpu) uint8_t gpu[sizeof(VirtioGpu)];
};

alignas(Device) uint8_t device_storage[sizeof(Device)];
bool searched = false;

struct Search
{
    Pci::ConfigSpace* config;
    FrameSource* frames;
    VirtioGpu* found;
};

bool Visit(const Pci::Function& function, void* context)
{
    auto* search = static_cast<Search*>(context);
    if (function.vendor != Virtio::PciVendor ||
        function.device != Virtio::ModernDeviceBase + VirtioGpuDeviceType)
    {
        return true;
    }
    auto* device = new (device_storage) Device();
    if (!device->channel.Initialize(*search->config, function))
    {
        device->channel.Stop();
        return false;
    }
    auto* gpu = new (device->gpu) VirtioGpu(device->channel, *search->frames);
    if (!gpu->Probe())
    {
        device->channel.Stop();
        return false;
    }
    search->found = gpu;
    return false;
}

} // namespace

Backend* FindVirtioGpu(const void* platform_data, FrameSource& frames)
{
    if (searched)
    {
        return nullptr;
    }
    searched = true;
    Pci::ConfigSpace* config = Arch::Pci::Initialize(platform_data);
    if (config == nullptr)
    {
        return nullptr;
    }
    Search search{config, &frames, nullptr};
    Pci::Enumerate(*config, Visit, &search);
    return search.found;
}

} // namespace FeatherOS::Display
