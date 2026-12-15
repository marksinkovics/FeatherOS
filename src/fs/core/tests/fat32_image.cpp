// SPDX-License-Identifier: MIT OR Apache-2.0
#include "tests/fat32_image.h"

#include "common/little_endian.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>

namespace FeatherDisk::Tests
{

namespace
{

constexpr std::uint32_t EntrySize = 32;
constexpr std::uint8_t DirectoryAttribute = 0x10;
constexpr std::uint8_t ArchiveAttribute = 0x20;
constexpr std::uint8_t LongNameAttribute = 0x0F;
constexpr std::uint32_t LongNameCharacters = 13;
constexpr std::uint16_t SampleDate = ((2024 - 1980) << 9) | (5 << 5) | 17;
constexpr std::uint16_t SampleTime = (13 << 11) | (45 << 5) | (30 / 2);

std::vector<std::uint16_t> Utf16Of(std::string_view text)
{
    std::vector<std::uint16_t> units;
    for (std::size_t index = 0; index < text.size();)
    {
        const auto lead = static_cast<std::uint8_t>(text[index]);
        std::uint32_t code = lead;
        std::size_t length = 1;
        if (lead >= 0xF0)
        {
            code = lead & 0x07U;
            length = 4;
        }
        else if (lead >= 0xE0)
        {
            code = lead & 0x0FU;
            length = 3;
        }
        else if (lead >= 0xC0)
        {
            code = lead & 0x1FU;
            length = 2;
        }
        for (std::size_t next = 1; next < length; ++next)
        {
            code = (code << 6) | (static_cast<std::uint8_t>(text[index + next]) & 0x3FU);
        }
        index += length;
        if (code >= 0x10000)
        {
            code -= 0x10000;
            units.push_back(static_cast<std::uint16_t>(0xD800 + (code >> 10)));
            units.push_back(static_cast<std::uint16_t>(0xDC00 + (code & 0x3FFU)));
        }
        else
        {
            units.push_back(static_cast<std::uint16_t>(code));
        }
    }
    return units;
}

std::uint8_t Checksum(const std::array<std::uint8_t, 11>& short_name)
{
    std::uint8_t sum = 0;
    for (const std::uint8_t byte : short_name)
    {
        sum = static_cast<std::uint8_t>(((sum & 1U) << 7) + (sum >> 1) + byte);
    }
    return sum;
}

void WriteShortEntry(std::uint8_t* entry, const std::array<std::uint8_t, 11>& short_name,
                     std::uint8_t attributes, std::uint32_t first_cluster, std::uint32_t size)
{
    std::memset(entry, 0, EntrySize);
    std::memcpy(entry, short_name.data(), short_name.size());
    entry[11] = attributes;
    StoreLittleEndian(entry + 14, SampleTime);
    StoreLittleEndian(entry + 16, SampleDate);
    StoreLittleEndian(entry + 18, SampleDate);
    StoreLittleEndian(entry + 20, static_cast<std::uint16_t>(first_cluster >> 16));
    StoreLittleEndian(entry + 22, SampleTime);
    StoreLittleEndian(entry + 24, SampleDate);
    StoreLittleEndian(entry + 26, static_cast<std::uint16_t>(first_cluster & 0xFFFFU));
    StoreLittleEndian(entry + 28, size);
}

std::array<std::uint8_t, 11> ShortNameOf(std::string_view text)
{
    std::array<std::uint8_t, 11> name{};
    name.fill(' ');
    std::memcpy(name.data(), text.data(), std::min<std::size_t>(text.size(), name.size()));
    return name;
}

} // namespace

Fat32Image::Fat32Image(Fat32Layout image_layout)
    : layout(image_layout), device(image_layout.sector_size, image_layout.sectors)
{
    const std::uint32_t estimate =
        (layout.sectors - layout.reserved_sectors) / layout.sectors_per_cluster;
    fat_sectors = ((estimate + 2) * 4 + layout.sector_size - 1) / layout.sector_size;
    const std::uint32_t data_start = layout.reserved_sectors + layout.fat_count * fat_sectors;
    cluster_count = std::min((layout.sectors - data_start) / layout.sectors_per_cluster,
                             fat_sectors * layout.sector_size / 4 - 2);

    std::uint8_t* boot = device.Sector(0).data();
    boot[0] = 0xEB;
    boot[1] = 0x58;
    boot[2] = 0x90;
    std::memcpy(boot + 3, "MSWIN4.1", 8);
    StoreLittleEndian(boot + 11, static_cast<std::uint16_t>(layout.sector_size));
    boot[13] = static_cast<std::uint8_t>(layout.sectors_per_cluster);
    StoreLittleEndian(boot + 14, static_cast<std::uint16_t>(layout.reserved_sectors));
    boot[16] = static_cast<std::uint8_t>(layout.fat_count);
    boot[21] = 0xF8;
    StoreLittleEndian(boot + 24, std::uint16_t{63});
    StoreLittleEndian(boot + 26, std::uint16_t{255});
    StoreLittleEndian(boot + 32, layout.sectors);
    StoreLittleEndian(boot + 36, fat_sectors);
    StoreLittleEndian(boot + 44, RootCluster);
    StoreLittleEndian(boot + 48, std::uint16_t{1});
    StoreLittleEndian(boot + 50, std::uint16_t{6});
    boot[64] = 0x80;
    boot[66] = 0x29;
    StoreLittleEndian(boot + 67, std::uint32_t{0x12345678});
    std::memcpy(boot + 71, "NO NAME    FAT32   ", 19);
    boot[510] = 0x55;
    boot[511] = 0xAA;

    std::uint8_t* info = device.Sector(1).data();
    StoreLittleEndian(info, std::uint32_t{0x41615252});
    StoreLittleEndian(info + 484, std::uint32_t{0x61417272});
    StoreLittleEndian(info + 488, std::uint32_t{0xFFFFFFFF});
    StoreLittleEndian(info + 492, std::uint32_t{0xFFFFFFFF});
    StoreLittleEndian(info + 508, std::uint32_t{0xAA550000});

    SetFatEntry(0, 0x0FFFFFF8);
    SetFatEntry(1, EndOfChain);
    SetFatEntry(RootCluster, EndOfChain);
}

MemoryDevice& Fat32Image::Device()
{
    return device;
}

std::span<std::uint8_t> Fat32Image::BootSector()
{
    return device.Sector(0);
}

std::uint32_t Fat32Image::ClusterSize() const
{
    return layout.sectors_per_cluster * layout.sector_size;
}

std::uint32_t Fat32Image::ClusterCount() const
{
    return cluster_count;
}

std::uint32_t Fat32Image::FatEntry(std::uint32_t cluster, std::uint32_t copy)
{
    const std::size_t offset =
        (std::size_t{layout.reserved_sectors} + std::size_t{copy} * fat_sectors) *
            layout.sector_size +
        std::size_t{cluster} * 4;
    return LoadLittleEndian<std::uint32_t>(device.Bytes().data() + offset);
}

void Fat32Image::SetFatEntry(std::uint32_t cluster, std::uint32_t value)
{
    for (std::uint32_t copy = 0; copy < layout.fat_count; ++copy)
    {
        const std::size_t offset =
            (std::size_t{layout.reserved_sectors} + std::size_t{copy} * fat_sectors) *
                layout.sector_size +
            std::size_t{cluster} * 4;
        StoreLittleEndian(device.Bytes().data() + offset, value);
    }
}

std::span<std::uint8_t> Fat32Image::Cluster(std::uint32_t cluster)
{
    const std::size_t data_start = layout.reserved_sectors + layout.fat_count * fat_sectors;
    const std::size_t sector = data_start + std::size_t{cluster - 2} * layout.sectors_per_cluster;
    return device.Bytes().subspan(sector * layout.sector_size, ClusterSize());
}

std::vector<std::uint32_t> Fat32Image::Allocate(std::uint32_t count, bool fragmented)
{
    std::vector<std::uint32_t> chain;
    for (std::uint32_t index = 0; index < count; ++index)
    {
        REQUIRE(next_free < cluster_count + 2);
        chain.push_back(next_free);
        next_free += fragmented ? 2 : 1;
    }
    for (std::size_t index = 0; index < chain.size(); ++index)
    {
        SetFatEntry(chain[index], index + 1 < chain.size() ? chain[index + 1] : EndOfChain);
        std::ranges::fill(Cluster(chain[index]), std::uint8_t{0});
    }
    return chain;
}

std::uint8_t* Fat32Image::NextEntry(std::uint32_t directory)
{
    const std::uint32_t per_cluster = ClusterSize() / EntrySize;
    const std::uint32_t index = used_entries[directory]++;
    std::uint32_t cluster = directory;
    for (std::uint32_t step = 0; step < index / per_cluster; ++step)
    {
        const std::uint32_t next = FatEntry(cluster);
        if (next >= 0x0FFFFFF8)
        {
            const std::uint32_t added = Allocate(1)[0];
            SetFatEntry(cluster, added);
            cluster = added;
        }
        else
        {
            cluster = next;
        }
    }
    return Cluster(cluster).data() + std::size_t{index % per_cluster} * EntrySize;
}

std::array<std::uint8_t, 11> Fat32Image::GeneratedShortName()
{
    const std::string text = "F" + std::to_string(1000000 + ++short_names).substr(1);
    return ShortNameOf(text);
}

void Fat32Image::WriteEntries(std::uint32_t directory, std::string_view long_name,
                              std::array<std::uint8_t, 11> short_name, std::uint8_t attributes,
                              std::uint32_t first_cluster, std::uint32_t size)
{
    std::vector<std::uint16_t> units = Utf16Of(long_name);
    const auto count =
        static_cast<std::uint32_t>((units.size() + LongNameCharacters - 1) / LongNameCharacters);
    if (units.size() % LongNameCharacters != 0)
    {
        units.push_back(0);
    }
    units.resize(std::size_t{count} * LongNameCharacters, 0xFFFF);
    static constexpr std::array<std::uint32_t, LongNameCharacters> Offsets = {
        1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    const std::uint8_t checksum = Checksum(short_name);
    for (std::uint32_t order = count; order >= 1; --order)
    {
        std::uint8_t* entry = NextEntry(directory);
        std::memset(entry, 0, EntrySize);
        entry[0] = static_cast<std::uint8_t>(order | (order == count ? 0x40U : 0U));
        entry[11] = LongNameAttribute;
        entry[13] = checksum;
        for (std::uint32_t slot = 0; slot < LongNameCharacters; ++slot)
        {
            StoreLittleEndian(entry + Offsets[slot],
                              units[std::size_t{order - 1} * LongNameCharacters + slot]);
        }
    }
    WriteShortEntry(NextEntry(directory), short_name, attributes, first_cluster, size);
}

std::uint32_t Fat32Image::AddFile(std::uint32_t directory, std::string_view long_name,
                                  const std::string& contents, bool fragmented,
                                  std::string_view short_name)
{
    const auto clusters =
        static_cast<std::uint32_t>((contents.size() + ClusterSize() - 1) / ClusterSize());
    const std::vector<std::uint32_t> chain = Allocate(clusters, fragmented);
    for (std::size_t index = 0; index < chain.size(); ++index)
    {
        const std::size_t offset = index * ClusterSize();
        const std::size_t length = std::min<std::size_t>(ClusterSize(), contents.size() - offset);
        std::memcpy(Cluster(chain[index]).data(), contents.data() + offset, length);
    }
    const std::uint32_t first = chain.empty() ? 0 : chain[0];
    WriteEntries(directory, long_name,
                 short_name.empty() ? GeneratedShortName() : ShortNameOf(short_name),
                 ArchiveAttribute, first, static_cast<std::uint32_t>(contents.size()));
    return first;
}

std::uint32_t Fat32Image::AddDirectory(std::uint32_t directory, std::string_view long_name,
                                       std::string_view short_name)
{
    const std::uint32_t cluster = Allocate(1)[0];
    WriteShortEntry(NextEntry(cluster), ShortNameOf("."), DirectoryAttribute, cluster, 0);
    WriteShortEntry(NextEntry(cluster), ShortNameOf(".."), DirectoryAttribute,
                    directory == RootCluster ? 0 : directory, 0);
    WriteEntries(directory, long_name,
                 short_name.empty() ? GeneratedShortName() : ShortNameOf(short_name),
                 DirectoryAttribute, cluster, 0);
    return cluster;
}

} // namespace FeatherDisk::Tests
