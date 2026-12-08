#include "fake_fw_cfg.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

namespace FeatherOS::Testing
{
namespace
{

constexpr uint32_t DmaFeature = 2;
constexpr uint32_t ControlError = 1;
constexpr uint32_t ControlWrite = 16;
constexpr uint32_t ControlSelect = 8;

void PutBigEndian(std::vector<uint8_t>& bytes, uint64_t value, int width)
{
    for (int shift = (width - 1) * 8; shift >= 0; shift -= 8)
    {
        bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
}

uint64_t GetBigEndian(const volatile uint8_t* bytes, int width)
{
    uint64_t value = 0;
    for (int index = 0; index < width; ++index)
    {
        value = (value << 8) | bytes[index];
    }
    return value;
}

} // namespace

FakeFwCfg::FakeFwCfg(PhysicalMemory& memory) : memory_(memory)
{
}

std::vector<uint8_t> FakeFwCfg::Item(uint16_t key) const
{
    std::vector<uint8_t> item;
    if (key == Firmware::KeySignature)
    {
        item.assign(signature.begin(), signature.end());
    }
    else if (key == Firmware::KeyFeatures)
    {
        for (int index = 0; index < 4; ++index)
        {
            item.push_back(static_cast<uint8_t>(features >> (8 * index)));
        }
    }
    else if (key == Firmware::KeyDirectory)
    {
        PutBigEndian(item, directory_count.value_or(static_cast<uint32_t>(files.size())), 4);
        for (const File& file : files)
        {
            PutBigEndian(item, file.announced_size.value_or(static_cast<uint32_t>(file.content.size())),
                         4);
            PutBigEndian(item, file.selector, 2);
            // Reserved, and not zero, so that a reader that takes it for part of the selector
            // or the size is seen.
            PutBigEndian(item, 0xEEFF, 2);
            for (size_t index = 0; index < Firmware::FileNameSize; ++index)
            {
                item.push_back(index < file.name.size() ? static_cast<uint8_t>(file.name[index])
                                                        : 0);
            }
        }
    }
    else
    {
        for (const File& file : files)
        {
            if (file.selector == key)
            {
                item = file.content;
            }
        }
    }
    return item;
}

void FakeFwCfg::Select(uint16_t key)
{
    current_key_ = key;
    current_ = Item(key);
    position_ = 0;
    if (key == Firmware::KeyFeatures)
    {
        feature_bytes_read_ = 0;
    }
}

uint8_t FakeFwCfg::ReadByte()
{
    ++data_reads;
    const uint8_t value = position_ < current_.size() ? current_[position_] : 0;
    ++position_;
    if (current_key_ == Firmware::KeyFeatures && ++feature_bytes_read_ == 4)
    {
        features_seen_ = true;
    }
    return value;
}

void FakeFwCfg::StartDma(uint64_t descriptor_physical)
{
    if ((features & DmaFeature) == 0)
    {
        FAIL("the DMA register was written on a device that has none (an external abort)");
    }
    if (!features_seen_)
    {
        FAIL("the DMA register was written before the feature bits were read");
    }
    volatile uint8_t* descriptor = memory_.Translate(descriptor_physical, 16);
    REQUIRE(descriptor != nullptr);

    DmaRecord record = {};
    record.descriptor_physical = descriptor_physical;
    for (int index = 0; index < 16; ++index)
    {
        record.descriptor[index] = descriptor[index];
    }
    record.control = static_cast<uint32_t>(GetBigEndian(descriptor, 4));
    record.length = static_cast<uint32_t>(GetBigEndian(descriptor + 4, 4));
    record.address = GetBigEndian(descriptor + 8, 8);
    volatile uint8_t* payload = memory_.Translate(record.address, record.length);
    REQUIRE(payload != nullptr);
    record.payload.assign(payload, payload + record.length);
    dma.push_back(record);
    if (on_dma)
    {
        on_dma(record);
    }

    if (dma_mode == DmaMode::Hang)
    {
        return;
    }
    uint32_t result = 0;
    const auto selector = static_cast<uint16_t>(record.control >> 16);
    File* target = nullptr;
    for (File& file : files)
    {
        if (file.selector == selector)
        {
            target = &file;
        }
    }
    const bool accepted = (record.control & 0xFFFF) == (ControlSelect | ControlWrite) &&
                          target != nullptr && record.length <= target->content.size();
    if (dma_mode == DmaMode::Error || !accepted)
    {
        result = ControlError;
    }
    else
    {
        std::copy(record.payload.begin(), record.payload.end(), target->content.begin());
    }
    for (int index = 0; index < 4; ++index)
    {
        descriptor[index] = static_cast<uint8_t>(result >> (24 - 8 * index));
    }
}

} // namespace FeatherOS::Testing
