#include "virtio_rng.h"

#include "kernel/arch/pci.h"
#include "kernel/memory/dma.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/pci/pci.h"
#include "kernel/random.h"
#include "kernel/scheduler.h"
#include "kernel/sync/mutex.h"
#include "kernel/time/timer.h"
#include "kernel/virtio/pci_transport.h"
#include "kernel/virtio/virtqueue.h"

namespace FeatherOS::Entropy
{
namespace
{

constexpr uint16_t VirtioRngDeviceType = 4;
constexpr uint16_t QueueSize = 8;
constexpr uint32_t RequestBytes = 64;
constexpr uint64_t TimeoutMilliseconds = 100;
constexpr uint32_t DeviceCreditBits = 256;

Sync::Mutex rng_lock;
Virtio::PciTransport transport;
Virtio::Virtqueue queue;
Memory::Dma::Buffer memory = {};
bool ready = false;
Pci::ConfigSpace* config_space = nullptr;

bool ReadOnce(uint8_t* buffer, uint32_t length)
{
    const Virtio::Virtqueue::Segment segment = {memory.physical, length, true};
    uint16_t head;
    if (!queue.PostChain(&segment, 1, &head))
    {
        return false;
    }
    Memory::Dma::ProducerBarrier();
    transport.Notify(0);
    const uint64_t deadline = Time::UptimeMilliseconds() + TimeoutMilliseconds;
    uint16_t used;
    uint32_t written;
    while (!queue.PopUsedChain(&used, &written))
    {
        if (Time::UptimeMilliseconds() > deadline)
        {
            // The device keeps the buffer; stop using the device rather than race its DMA.
            ready = false;
            return false;
        }
        Scheduler::Yield();
    }
    Memory::Dma::ConsumerBarrier();
    if (used != head || written == 0 || written > length)
    {
        return false;
    }
    for (uint32_t index = 0; index < written; ++index)
    {
        buffer[index] = memory.address[index];
        memory.address[index] = 0;
    }
    return written == length;
}

bool Read(uint8_t* buffer, size_t length)
{
    Sync::MutexGuard guard(rng_lock);
    if (!ready)
    {
        return false;
    }
    while (length > 0)
    {
        uint32_t chunk = length < RequestBytes ? static_cast<uint32_t>(length) : RequestBytes;
        // A device may answer with fewer bytes than asked; each short answer is retried.
        if (!ReadOnce(buffer, chunk))
        {
            return false;
        }
        buffer += chunk;
        length -= chunk;
    }
    return true;
}

bool Visit(const Pci::Function& function, void*)
{
    if (function.vendor != Virtio::PciVendor ||
        function.device != Virtio::ModernDeviceBase + VirtioRngDeviceType)
    {
        return true;
    }
    if (!transport.Initialize(*config_space, function) ||
        !queue.Allocate(QueueSize, Memory::HhdmOffset()) ||
        !Memory::Dma::Allocate(Memory::PageSize, UINT64_MAX, &memory) || !transport.Negotiate(0))
    {
        transport.Reset();
        return false;
    }
    queue.Reset();
    queue.SuppressInterrupts();
    if (!transport.SetQueue(0, queue))
    {
        transport.Reset();
        return false;
    }
    transport.Start();
    ready = true;
    return false;
}

} // namespace

bool InitializeVirtioRng(const void* platform_data)
{
    config_space = Arch::Pci::Initialize(platform_data);
    if (config_space == nullptr)
    {
        return false;
    }
    Pci::Enumerate(*config_space, Visit, nullptr);
    if (!ready)
    {
        return false;
    }
    uint8_t seed[32];
    if (!Read(seed, sizeof(seed)))
    {
        return false;
    }
    Random::AddEntropy(Random::Source::VirtioRng, seed, sizeof(seed), DeviceCreditBits);
    for (uint8_t& byte : seed)
    {
        byte = 0;
    }
    Random::SetDeviceReader(Read);
    return true;
}

} // namespace FeatherOS::Entropy
