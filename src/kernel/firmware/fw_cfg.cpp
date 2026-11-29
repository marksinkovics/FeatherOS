#include "kernel/firmware/fw_cfg.h"

namespace FeatherOS::Firmware
{
namespace
{

constexpr uint32_t ControlError = 1U << 0;
constexpr uint32_t ControlSelect = 1U << 3;
constexpr uint32_t ControlWrite = 1U << 4;
constexpr uint32_t FeatureDma = 1U << 1;
constexpr uint32_t EntrySize = 64;

uint32_t ReadBigEndian32(FwCfgPort& port)
{
    uint32_t value = 0;
    for (int index = 0; index < 4; ++index)
    {
        value = (value << 8) | port.ReadByte();
    }
    return value;
}

uint32_t ReadLittleEndian32(FwCfgPort& port)
{
    uint32_t value = 0;
    for (int index = 0; index < 4; ++index)
    {
        value |= static_cast<uint32_t>(port.ReadByte()) << (8 * index);
    }
    return value;
}

void StoreBigEndian32(volatile uint8_t* destination, uint32_t value)
{
    for (int index = 0; index < 4; ++index)
    {
        destination[index] = static_cast<uint8_t>(value >> (24 - 8 * index));
    }
}

void StoreBigEndian64(volatile uint8_t* destination, uint64_t value)
{
    for (int index = 0; index < 8; ++index)
    {
        destination[index] = static_cast<uint8_t>(value >> (56 - 8 * index));
    }
}

// Whether the entry's 56 name bytes hold name and then a NUL, never reading name past its NUL.
bool NameMatches(const uint8_t* entry_name, const char* name)
{
    for (uint32_t index = 0; index < FileNameSize; ++index)
    {
        const auto wanted = static_cast<uint8_t>(name[index]);
        if (entry_name[index] != wanted)
        {
            return false;
        }
        if (wanted == 0)
        {
            return true;
        }
    }
    return false;
}

} // namespace

FwCfg::FwCfg(FwCfgPort& port) : port_(port) {}

FwCfgStatus FwCfg::Probe()
{
    ready_ = false;
    port_.Select(KeySignature);
    const uint8_t expected[4] = {'Q', 'E', 'M', 'U'};
    bool signature = true;
    for (const uint8_t byte : expected)
    {
        if (port_.ReadByte() != byte)
        {
            signature = false;
        }
    }
    if (!signature)
    {
        return FwCfgStatus::NoDevice;
    }
    port_.Select(KeyFeatures);
    if ((ReadLittleEndian32(port_) & FeatureDma) == 0)
    {
        return FwCfgStatus::NoDma;
    }
    ready_ = true;
    return FwCfgStatus::Ok;
}

FwCfgStatus FwCfg::Find(const char* name, FwCfgFile* file)
{
    if (!ready_)
    {
        return FwCfgStatus::NoDevice;
    }
    if (name == nullptr || file == nullptr)
    {
        return FwCfgStatus::NotFound;
    }
    port_.Select(KeyDirectory);
    const uint32_t count = ReadBigEndian32(port_);
    if (count > MaxFiles)
    {
        return FwCfgStatus::NotFound;
    }
    for (uint32_t index = 0; index < count; ++index)
    {
        uint8_t entry[EntrySize];
        for (uint32_t offset = 0; offset < EntrySize; ++offset)
        {
            entry[offset] = port_.ReadByte();
        }
        if (!NameMatches(entry + 8, name))
        {
            continue;
        }
        const uint32_t size = (static_cast<uint32_t>(entry[0]) << 24) |
                              (static_cast<uint32_t>(entry[1]) << 16) |
                              (static_cast<uint32_t>(entry[2]) << 8) | entry[3];
        const auto selector = static_cast<uint16_t>((entry[4] << 8) | entry[5]);
        if (selector < FirstFileSelector)
        {
            return FwCfgStatus::NotFound;
        }
        file->size = size;
        file->selector = selector;
        return FwCfgStatus::Ok;
    }
    return FwCfgStatus::NotFound;
}

FwCfgStatus FwCfg::Write(const FwCfgFile& file, const Memory::Dma::Buffer& staging, uint32_t length)
{
    if (!ready_)
    {
        return FwCfgStatus::NoDma;
    }
    if (staging.address == nullptr || length == 0 || length > file.size ||
        file.selector < FirstFileSelector || staging.size < StagingPayload + length ||
        staging.physical > UINT64_MAX - StagingPayload)
    {
        return FwCfgStatus::Refused;
    }

    volatile uint8_t* descriptor = staging.address;
    StoreBigEndian32(descriptor,
                     (static_cast<uint32_t>(file.selector) << 16) | ControlSelect | ControlWrite);
    StoreBigEndian32(descriptor + 4, length);
    StoreBigEndian64(descriptor + 8, staging.physical + StagingPayload);
    Memory::Dma::ProducerBarrier();
    port_.StartDma(staging.physical);

    for (uint32_t poll = 0; poll < PollLimit; ++poll)
    {
        uint32_t control = 0;
        for (uint32_t index = 0; index < 4; ++index)
        {
            control = (control << 8) | descriptor[index];
        }
        if (control == 0)
        {
            Memory::Dma::ConsumerBarrier();
            return FwCfgStatus::Ok;
        }
        if ((control & ControlError) != 0)
        {
            Memory::Dma::ConsumerBarrier();
            return FwCfgStatus::Refused;
        }
    }
    return FwCfgStatus::TimedOut;
}

} // namespace FeatherOS::Firmware
