#include "pci_transport.h"

#include "kernel/memory/device_memory.h"

namespace FeatherOS::Virtio
{
namespace
{

constexpr uint16_t StatusRegister = 0x06;
constexpr uint32_t StatusCapabilityList = 1U << 20;
constexpr uint16_t CapabilityPointer = 0x34;
constexpr uint8_t CapabilityVendor = 0x09;
constexpr uint8_t CommonConfig = 1;
constexpr uint8_t NotifyConfig = 2;
constexpr uint8_t IsrConfig = 3;
constexpr uint8_t DeviceConfig = 4;
constexpr uint32_t MaximumBars = 6;
constexpr uint32_t CommonConfigBytes = 0x38;

constexpr uint32_t DeviceFeatureSelect = 0x00;
constexpr uint32_t DeviceFeature = 0x04;
constexpr uint32_t DriverFeatureSelect = 0x08;
constexpr uint32_t DriverFeature = 0x0C;
constexpr uint32_t QueueCountOffset = 0x12;
constexpr uint32_t DeviceStatus = 0x14;
constexpr uint32_t QueueSelect = 0x16;
constexpr uint32_t QueueSizeOffset = 0x18;
constexpr uint32_t QueueMsixVector = 0x1A;
constexpr uint32_t QueueEnable = 0x1C;
constexpr uint32_t QueueNotifyOffset = 0x1E;
constexpr uint32_t QueueDescriptor = 0x20;
constexpr uint32_t QueueDriver = 0x28;
constexpr uint32_t QueueDevice = 0x30;

constexpr uint8_t StatusAcknowledge = 1;
constexpr uint8_t StatusDriver = 2;
constexpr uint8_t StatusDriverOk = 4;
constexpr uint8_t StatusFeaturesOk = 8;
constexpr uint8_t StatusFailed = 128;
constexpr uint16_t NoVector = 0xFFFF;
constexpr uint32_t ResetPolls = 1000000;

uint8_t Read8(uintptr_t base, uint32_t offset)
{
    return *reinterpret_cast<volatile uint8_t*>(base + offset);
}

uint16_t Read16(uintptr_t base, uint32_t offset)
{
    return *reinterpret_cast<volatile uint16_t*>(base + offset);
}

uint32_t Read32(uintptr_t base, uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t*>(base + offset);
}

void Write8(uintptr_t base, uint32_t offset, uint8_t value)
{
    *reinterpret_cast<volatile uint8_t*>(base + offset) = value;
}

void Write16(uintptr_t base, uint32_t offset, uint16_t value)
{
    *reinterpret_cast<volatile uint16_t*>(base + offset) = value;
}

void Write32(uintptr_t base, uint32_t offset, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t*>(base + offset) = value;
}

void Write64(uintptr_t base, uint32_t offset, uint64_t value)
{
    Write32(base, offset, static_cast<uint32_t>(value));
    Write32(base, offset + 4, static_cast<uint32_t>(value >> 32));
}

uint8_t ConfigByte(Pci::ConfigSpace& config, const Pci::Function& function, uint16_t offset)
{
    const uint32_t word = config.Read32(function.address, static_cast<uint16_t>(offset & ~3U));
    return static_cast<uint8_t>(word >> (8 * (offset & 3U)));
}

} // namespace

bool PciTransport::MapRegion(Pci::ConfigSpace& config, const Pci::Function& function, uint8_t bar,
                             uint32_t offset, uint32_t length, Region* region)
{
    if (bar >= MaximumBars)
    {
        return false;
    }
    if (bar_bases[bar] == 0)
    {
        Pci::Bar found;
        if (!Pci::ReadBar(config, function, bar, &found) || found.is_io || found.address == 0)
        {
            return false;
        }
        bar_bases[bar] = Memory::MapDevice(found.address, found.size);
        if (bar_bases[bar] == 0)
        {
            return false;
        }
        bar_sizes[bar] = found.size;
    }
    // The capability must lie inside the BAR, or the accesses would reach other devices.
    if (offset > bar_sizes[bar] || length > bar_sizes[bar] - offset)
    {
        return false;
    }
    region->base = bar_bases[bar] + offset;
    region->length = length;
    return true;
}

bool PciTransport::Initialize(Pci::ConfigSpace& config, const Pci::Function& function)
{
    if ((config.Read32(function.address, StatusRegister & ~3U) & StatusCapabilityList) == 0)
    {
        return false;
    }
    uint16_t offset = ConfigByte(config, function, CapabilityPointer) & 0xFCU;
    for (uint32_t step = 0; offset != 0 && step < Pci::MaximumCapabilitySteps; ++step)
    {
        const uint8_t id = ConfigByte(config, function, offset);
        const auto next = static_cast<uint16_t>(ConfigByte(config, function, offset + 1) & 0xFCU);
        if (id == CapabilityVendor)
        {
            const uint8_t type = ConfigByte(config, function, offset + 3);
            const uint8_t bar = ConfigByte(config, function, offset + 4);
            const uint32_t region_offset =
                config.Read32(function.address, static_cast<uint16_t>(offset + 8));
            const uint32_t length =
                config.Read32(function.address, static_cast<uint16_t>(offset + 12));
            Region* target = nullptr;
            switch (type)
            {
            case CommonConfig:
                target = &common;
                break;
            case NotifyConfig:
                target = &notify;
                notify_multiplier =
                    config.Read32(function.address, static_cast<uint16_t>(offset + 16));
                break;
            case IsrConfig:
                target = &isr;
                break;
            case DeviceConfig:
                target = &device;
                break;
            default:
                break;
            }
            // The first capability of each type is the preferred one.
            if (target != nullptr && target->base == 0)
            {
                MapRegion(config, function, bar, region_offset, length, target);
            }
        }
        offset = next;
    }
    if (common.base == 0 || notify.base == 0 || common.length < CommonConfigBytes)
    {
        return false;
    }
    Pci::EnableDevice(config, function, true);
    return true;
}

void PciTransport::Reset()
{
    Write8(common.base, DeviceStatus, 0);
    for (uint32_t poll = 0; poll < ResetPolls && Read8(common.base, DeviceStatus) != 0; ++poll)
    {
    }
}

bool PciTransport::Negotiate(uint64_t wanted)
{
    Reset();
    Write8(common.base, DeviceStatus, StatusAcknowledge);
    Write8(common.base, DeviceStatus, StatusAcknowledge | StatusDriver);
    Write32(common.base, DeviceFeatureSelect, 0);
    uint64_t offered = Read32(common.base, DeviceFeature);
    Write32(common.base, DeviceFeatureSelect, 1);
    offered |= static_cast<uint64_t>(Read32(common.base, DeviceFeature)) << 32;
    const uint64_t accepted = offered & (wanted | FeatureVersion1);
    if ((accepted & FeatureVersion1) == 0)
    {
        Write8(common.base, DeviceStatus, StatusFailed);
        return false;
    }
    Write32(common.base, DriverFeatureSelect, 0);
    Write32(common.base, DriverFeature, static_cast<uint32_t>(accepted));
    Write32(common.base, DriverFeatureSelect, 1);
    Write32(common.base, DriverFeature, static_cast<uint32_t>(accepted >> 32));
    Write8(common.base, DeviceStatus, StatusAcknowledge | StatusDriver | StatusFeaturesOk);
    if ((Read8(common.base, DeviceStatus) & StatusFeaturesOk) == 0)
    {
        Write8(common.base, DeviceStatus, StatusFailed);
        return false;
    }
    return true;
}

uint16_t PciTransport::QueueCount()
{
    return Read16(common.base, QueueCountOffset);
}

void PciTransport::SelectQueue(uint16_t queue)
{
    Write16(common.base, QueueSelect, queue);
}

uint16_t PciTransport::MaximumQueueSize(uint16_t queue)
{
    if (queue >= QueueCount())
    {
        return 0;
    }
    SelectQueue(queue);
    return Read16(common.base, QueueSizeOffset);
}

bool PciTransport::SetQueue(uint16_t queue, const Virtqueue& virtqueue)
{
    const uint16_t maximum = MaximumQueueSize(queue);
    if (maximum == 0 || virtqueue.Size() > maximum)
    {
        return false;
    }
    SelectQueue(queue);
    Write16(common.base, QueueSizeOffset, virtqueue.Size());
    Write16(common.base, QueueMsixVector, NoVector);
    Write64(common.base, QueueDescriptor, virtqueue.DescriptorAddress());
    Write64(common.base, QueueDriver, virtqueue.AvailableAddress());
    Write64(common.base, QueueDevice, virtqueue.UsedAddress());
    Write16(common.base, QueueEnable, 1);
    return true;
}

void PciTransport::Start()
{
    Write8(common.base, DeviceStatus,
           StatusAcknowledge | StatusDriver | StatusFeaturesOk | StatusDriverOk);
}

void PciTransport::Notify(uint16_t queue)
{
    SelectQueue(queue);
    const uint64_t offset =
        static_cast<uint64_t>(Read16(common.base, QueueNotifyOffset)) * notify_multiplier;
    if (offset + sizeof(uint16_t) > notify.length)
    {
        return;
    }
    Write16(notify.base, static_cast<uint32_t>(offset), queue);
}

uint8_t PciTransport::Status()
{
    return Read8(common.base, DeviceStatus);
}

uint32_t PciTransport::ReadDeviceConfig32(uint32_t offset)
{
    if (device.base == 0 || offset + sizeof(uint32_t) > device.length)
    {
        return 0;
    }
    return Read32(device.base, offset);
}

} // namespace FeatherOS::Virtio
