#include "virtio_sound.h"

#include "kernel/memory/page_allocator.h"
#include "kernel/scheduler.h"
#include "kernel/time/timer.h"

#include <new>

namespace FeatherOS::Audio
{
namespace
{

constexpr uint16_t ControlQueue = 0;
constexpr uint16_t TransmitQueue = 2;
constexpr uint16_t QueueSize = 16;
constexpr uint32_t ConfigStreams = 4;

constexpr uint32_t PcmInfo = 0x0100;
constexpr uint32_t PcmSetParameters = 0x0101;
constexpr uint32_t PcmPrepare = 0x0102;
constexpr uint32_t PcmStart = 0x0104;
constexpr uint32_t StatusOk = 0x8000;

constexpr uint32_t InfoBytes = 32;
constexpr uint32_t MaximumInfos = 8;
constexpr uint8_t DirectionOutput = 0;
constexpr uint8_t FormatS16 = 5;
constexpr uint8_t Rate48000 = 7;

constexpr uint32_t ResponseOffset = 512;
constexpr uint32_t SlotBytes = 2048;
constexpr uint32_t SlotStatus = 16;
constexpr uint32_t SlotData = 64;
constexpr uint64_t ControlTimeoutMilliseconds = 1000;

void Put32(volatile uint8_t* buffer, uint32_t offset, uint32_t value)
{
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        buffer[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
    }
}

uint32_t Get32(const volatile uint8_t* buffer, uint32_t offset)
{
    uint32_t value = 0;
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        value |= static_cast<uint32_t>(buffer[offset + byte]) << (8 * byte);
    }
    return value;
}

uint64_t Get64(const volatile uint8_t* buffer, uint32_t offset)
{
    return Get32(buffer, offset) | (static_cast<uint64_t>(Get32(buffer, offset + 4)) << 32);
}

alignas(VirtioSound) uint8_t device_storage[sizeof(VirtioSound)];
bool device_taken = false;

} // namespace

VirtioSound* VirtioSound::Probe(Pci::ConfigSpace& config, const Pci::Function& function)
{
    if (device_taken || function.vendor != Virtio::PciVendor ||
        function.device != Virtio::ModernDeviceBase + VirtioSoundDeviceType)
    {
        return nullptr;
    }
    device_taken = true;
    auto* device = new (device_storage) VirtioSound();
    if (!device->transport.Initialize(config, function) || !device->Allocate() ||
        !device->Configure())
    {
        device->transport.Reset();
        return nullptr;
    }
    return device;
}

bool VirtioSound::Allocate()
{
    const uint64_t hhdm = Memory::HhdmOffset();
    return control_queue.Allocate(QueueSize, hhdm) && transmit_queue.Allocate(QueueSize, hhdm) &&
           Memory::Dma::Allocate(Memory::PageSize, UINT64_MAX, &control_memory) &&
           Memory::Dma::Allocate(static_cast<uint64_t>(SlotBytes) * PeriodCount, UINT64_MAX,
                                 &transmit_memory);
}

bool VirtioSound::Configure()
{
    configured = false;
    for (bool& busy : slot_busy)
    {
        busy = false;
    }
    if (!transport.Negotiate(0))
    {
        return false;
    }
    control_queue.Reset();
    transmit_queue.Reset();
    control_queue.SuppressInterrupts();
    transmit_queue.SuppressInterrupts();
    if (!transport.SetQueue(ControlQueue, control_queue) ||
        !transport.SetQueue(TransmitQueue, transmit_queue))
    {
        transport.Reset();
        return false;
    }
    transport.Start();
    if (!FindOutputStream())
    {
        transport.Reset();
        return false;
    }
    volatile uint8_t* request = control_memory.address;
    Put32(request, 0, PcmSetParameters);
    Put32(request, 4, stream_id);
    Put32(request, 8, PeriodBytes * PeriodCount);
    Put32(request, 12, PeriodBytes);
    Put32(request, 16, 0);
    request[20] = Channels;
    request[21] = FormatS16;
    request[22] = Rate48000;
    request[23] = 0;
    if (!Control(24, 4) || !PcmCommand(PcmPrepare))
    {
        transport.Reset();
        return false;
    }
    configured = true;
    return true;
}

bool VirtioSound::FindOutputStream()
{
    uint32_t streams = transport.ReadDeviceConfig32(ConfigStreams);
    if (streams > MaximumInfos)
    {
        streams = MaximumInfos;
    }
    if (streams == 0)
    {
        return false;
    }
    volatile uint8_t* request = control_memory.address;
    Put32(request, 0, PcmInfo);
    Put32(request, 4, 0);
    Put32(request, 8, streams);
    Put32(request, 12, InfoBytes);
    if (!Control(16, 4 + streams * InfoBytes))
    {
        return false;
    }
    const volatile uint8_t* infos = control_memory.address + ResponseOffset + 4;
    for (uint32_t index = 0; index < streams; ++index)
    {
        const volatile uint8_t* info = infos + static_cast<size_t>(index) * InfoBytes;
        const bool output = info[24] == DirectionOutput;
        const bool stereo = info[25] <= Channels && info[26] >= Channels;
        const bool s16 = (Get64(info, 8) & (1ULL << FormatS16)) != 0;
        const bool rate = (Get64(info, 16) & (1ULL << Rate48000)) != 0;
        if (output && stereo && s16 && rate)
        {
            stream_id = index;
            return true;
        }
    }
    return false;
}

bool VirtioSound::Control(uint32_t request_bytes, uint32_t response_bytes)
{
    volatile uint8_t* response = control_memory.address + ResponseOffset;
    Put32(response, 0, 0);
    const Virtio::Virtqueue::Segment segments[] = {
        {control_memory.physical, request_bytes, false},
        {control_memory.physical + ResponseOffset, response_bytes, true}};
    uint16_t head;
    if (!control_queue.PostChain(segments, 2, &head))
    {
        return false;
    }
    transport.Notify(ControlQueue);
    const uint64_t deadline = Time::UptimeMilliseconds() + ControlTimeoutMilliseconds;
    uint16_t used;
    uint32_t length;
    while (!control_queue.PopUsedChain(&used, &length))
    {
        if (Time::UptimeMilliseconds() > deadline)
        {
            // The chain stays with the device; a reset takes it back.
            return false;
        }
        Scheduler::Yield();
    }
    return used == head && Get32(response, 0) == StatusOk;
}

bool VirtioSound::PcmCommand(uint32_t code)
{
    Put32(control_memory.address, 0, code);
    Put32(control_memory.address, 4, stream_id);
    return Control(8, 4);
}

bool VirtioSound::Start()
{
    if ((!configured && !Configure()) || !PcmCommand(PcmStart))
    {
        Stop();
        return false;
    }
    return true;
}

void VirtioSound::Stop()
{
    transport.Reset();
    configured = false;
    for (bool& busy : slot_busy)
    {
        busy = false;
    }
}

bool VirtioSound::Submit(const int16_t* samples)
{
    if (!configured && !Configure())
    {
        return false;
    }
    for (uint32_t slot = 0; slot < PeriodCount; ++slot)
    {
        if (slot_busy[slot])
        {
            continue;
        }
        volatile uint8_t* base = transmit_memory.address + static_cast<size_t>(slot) * SlotBytes;
        Put32(base, 0, stream_id);
        Put32(base, SlotStatus, 0);
        const auto* bytes = reinterpret_cast<const uint8_t*>(samples);
        for (uint32_t index = 0; index < PeriodBytes; ++index)
        {
            base[SlotData + index] = bytes[index];
        }
        const uint64_t physical =
            transmit_memory.physical + static_cast<uint64_t>(slot) * SlotBytes;
        const Virtio::Virtqueue::Segment segments[] = {{physical, 4, false},
                                                       {physical + SlotData, PeriodBytes, false},
                                                       {physical + SlotStatus, 8, true}};
        if (!transmit_queue.PostChain(segments, 3, &slot_heads[slot]))
        {
            return false;
        }
        slot_busy[slot] = true;
        transport.Notify(TransmitQueue);
        return true;
    }
    return false;
}

uint32_t VirtioSound::Reclaim()
{
    if (!configured)
    {
        return 0;
    }
    uint32_t done = 0;
    uint16_t head;
    uint32_t length;
    while (transmit_queue.PopUsedChain(&head, &length))
    {
        for (uint32_t slot = 0; slot < PeriodCount; ++slot)
        {
            if (slot_busy[slot] && slot_heads[slot] == head)
            {
                slot_busy[slot] = false;
                ++done;
                break;
            }
        }
    }
    return done;
}

uint32_t VirtioSound::StreamId() const
{
    return stream_id;
}

} // namespace FeatherOS::Audio
