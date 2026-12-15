// SPDX-License-Identifier: MIT OR Apache-2.0
#include "tests/exfat_image.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace FeatherDisk::Tests
{
namespace
{

constexpr std::uint32_t BootRegionSectors = 12;
constexpr std::uint32_t EntrySize = 32;
constexpr std::uint32_t NameUnitsPerEntry = 15;

void Store16(std::uint8_t* bytes, std::uint32_t value)
{
    bytes[0] = static_cast<std::uint8_t>(value);
    bytes[1] = static_cast<std::uint8_t>(value >> 8);
}

void Store32(std::uint8_t* bytes, std::uint32_t value)
{
    Store16(bytes, value & 0xFFFF);
    Store16(bytes + 2, value >> 16);
}

void Store64(std::uint8_t* bytes, std::uint64_t value)
{
    Store32(bytes, static_cast<std::uint32_t>(value));
    Store32(bytes + 4, static_cast<std::uint32_t>(value >> 32));
}

std::uint32_t Shift(std::uint32_t value)
{
    std::uint32_t shift = 0;
    while ((1U << shift) < value)
    {
        ++shift;
    }
    if ((1U << shift) != value)
    {
        throw std::invalid_argument("exFAT sizes are powers of two");
    }
    return shift;
}

std::uint16_t UpcaseOf(std::uint32_t unit)
{
    if ((unit >= 'a' && unit <= 'z') || (unit >= 0xE0 && unit <= 0xFE && unit != 0xF7) ||
        (unit >= 0x3B1 && unit <= 0x3C9 && unit != 0x3C2) || (unit >= 0x430 && unit <= 0x44F))
    {
        return static_cast<std::uint16_t>(unit - 0x20);
    }
    if (unit == 0xFF)
    {
        return 0x178;
    }
    if (unit >= 0x450 && unit <= 0x45F)
    {
        return static_cast<std::uint16_t>(unit - 0x50);
    }
    return static_cast<std::uint16_t>(unit);
}

constexpr std::uint32_t UpcaseLength = 0x460;

std::vector<std::uint16_t> Utf16Of(std::string_view text)
{
    std::vector<std::uint16_t> units;
    for (std::size_t index = 0; index < text.size();)
    {
        const auto lead = static_cast<std::uint8_t>(text[index]);
        std::uint32_t code = lead;
        std::size_t extra = 0;
        if (lead >= 0xF0)
        {
            code = lead & 0x07U;
            extra = 3;
        }
        else if (lead >= 0xE0)
        {
            code = lead & 0x0FU;
            extra = 2;
        }
        else if (lead >= 0xC0)
        {
            code = lead & 0x1FU;
            extra = 1;
        }
        for (std::size_t more = 1; more <= extra; ++more)
        {
            code = (code << 6) | (static_cast<std::uint8_t>(text[index + more]) & 0x3FU);
        }
        index += extra + 1;
        if (code >= 0x10000)
        {
            code -= 0x10000;
            units.push_back(static_cast<std::uint16_t>(0xD800 + (code >> 10)));
            units.push_back(static_cast<std::uint16_t>(0xDC00 + (code & 0x3FF)));
        }
        else
        {
            units.push_back(static_cast<std::uint16_t>(code));
        }
    }
    return units;
}

std::uint16_t RotateAdd16(std::uint16_t sum, std::uint8_t byte)
{
    return static_cast<std::uint16_t>(((sum & 1U) != 0 ? 0x8000U : 0U) + (sum >> 1) + byte);
}

std::uint32_t RotateAdd32(std::uint32_t sum, std::uint8_t byte)
{
    return ((sum & 1U) != 0 ? 0x80000000U : 0U) + (sum >> 1) + byte;
}

} // namespace

std::vector<std::uint16_t> ExFatUpcaseTable(bool compressed)
{
    std::vector<std::uint16_t> table;
    for (std::uint32_t unit = 0; unit < UpcaseLength;)
    {
        std::uint32_t end = unit;
        while (compressed && end < UpcaseLength && UpcaseOf(end) == end)
        {
            ++end;
        }
        if (end - unit > 2)
        {
            table.push_back(0xFFFF);
            table.push_back(static_cast<std::uint16_t>(end - unit));
            unit = end;
            continue;
        }
        table.push_back(UpcaseOf(unit));
        ++unit;
    }
    return table;
}

ExFatImage::ExFatImage(ExFatLayout image_layout)
    : layout(image_layout), device(image_layout.sector_size, image_layout.sectors)
{
    const std::uint32_t cluster_shift = Shift(layout.sectors_per_cluster);
    Shift(layout.sector_size);
    cluster_count = (layout.sectors - fat_offset) >> cluster_shift;
    fat_length = ((cluster_count + 2) * 4 + layout.sector_size - 1) / layout.sector_size;
    heap_offset = fat_offset + layout.fat_count * fat_length;
    cluster_count = (layout.sectors - heap_offset) >> cluster_shift;
    for (std::uint32_t copy = 0; copy < layout.fat_count; ++copy)
    {
        std::uint8_t* fat = device.Bytes().data() +
                            std::size_t{fat_offset + copy * fat_length} * layout.sector_size;
        Store32(fat, 0xFFFFFFF8);
        Store32(fat + 4, EndOfChain);
    }

    const std::uint32_t bitmap_bytes = (cluster_count + 7) / 8;
    const std::vector<std::uint32_t> bitmap =
        Allocate((bitmap_bytes + ClusterSize() - 1) / ClusterSize());
    bitmap_cluster = bitmap.front();
    std::vector<std::uint16_t> table = ExFatUpcaseTable(layout.compressed_upcase);
    const std::uint32_t upcase_bytes = static_cast<std::uint32_t>(table.size() * 2);
    const std::vector<std::uint32_t> upcase =
        Allocate((upcase_bytes + ClusterSize() - 1) / ClusterSize());
    const std::vector<std::uint32_t> root = Allocate(layout.root_clusters);
    root_cluster = root.front();
    directories[root_cluster].clusters = root;
    for (std::uint32_t used = 2; used < next_free; ++used)
    {
        MarkUsed(used);
    }

    std::vector<std::uint8_t> bytes(upcase_bytes);
    std::uint32_t checksum = 0;
    for (std::size_t index = 0; index < table.size(); ++index)
    {
        Store16(bytes.data() + index * 2, table[index]);
    }
    for (const std::uint8_t byte : bytes)
    {
        checksum = RotateAdd32(checksum, byte);
    }
    for (std::size_t offset = 0; offset < bytes.size(); offset += ClusterSize())
    {
        const std::size_t count = std::min<std::size_t>(ClusterSize(), bytes.size() - offset);
        std::memcpy(Cluster(upcase[offset / ClusterSize()]).data(), bytes.data() + offset, count);
    }

    std::uint8_t* entry = NextEntry(root_cluster);
    entry[0] = 0x81;
    Store32(entry + 20, bitmap_cluster);
    Store64(entry + 24, bitmap_bytes);
    entry = NextEntry(root_cluster);
    entry[0] = 0x82;
    Store32(entry + 4, checksum);
    Store32(entry + 20, upcase.front());
    Store64(entry + 24, upcase_bytes);
    WriteBoot();
}

void ExFatImage::WriteBoot()
{
    std::uint8_t* boot = BootRegion().data();
    boot[0] = 0xEB;
    boot[1] = 0x76;
    boot[2] = 0x90;
    std::memcpy(boot + 3, "EXFAT   ", 8);
    Store64(boot + 72, layout.sectors);
    Store32(boot + 80, fat_offset);
    Store32(boot + 84, fat_length);
    Store32(boot + 88, heap_offset);
    Store32(boot + 92, cluster_count);
    Store32(boot + 96, root_cluster);
    Store32(boot + 100, 0x12345678);
    Store16(boot + 104, 0x0100);
    boot[108] = static_cast<std::uint8_t>(Shift(layout.sector_size));
    boot[109] = static_cast<std::uint8_t>(Shift(layout.sectors_per_cluster));
    boot[110] = static_cast<std::uint8_t>(layout.fat_count);
    boot[111] = 0x80;
    boot[510] = 0x55;
    boot[511] = 0xAA;
    for (std::uint32_t sector = 1; sector <= 8; ++sector)
    {
        Store32(boot + std::size_t{sector + 1} * layout.sector_size - 4, 0xAA550000);
    }
    SealBoot();
}

void ExFatImage::SealBoot()
{
    std::uint8_t* boot = BootRegion().data();
    std::uint32_t checksum = 0;
    for (std::size_t index = 0; index < std::size_t{11} * layout.sector_size; ++index)
    {
        if (index != 106 && index != 107 && index != 112)
        {
            checksum = RotateAdd32(checksum, boot[index]);
        }
    }
    for (std::size_t offset = 0; offset < layout.sector_size; offset += 4)
    {
        Store32(boot + std::size_t{11} * layout.sector_size + offset, checksum);
    }
    std::memcpy(boot + std::size_t{BootRegionSectors} * layout.sector_size, boot,
                std::size_t{BootRegionSectors} * layout.sector_size);
}

MemoryDevice& ExFatImage::Device()
{
    return device;
}

std::span<std::uint8_t> ExFatImage::BootRegion()
{
    return device.Bytes().first(std::size_t{BootRegionSectors} * layout.sector_size);
}

std::uint32_t ExFatImage::RootCluster() const
{
    return root_cluster;
}

std::uint32_t ExFatImage::ClusterSize() const
{
    return layout.sector_size * layout.sectors_per_cluster;
}

std::uint32_t ExFatImage::ClusterCount() const
{
    return cluster_count;
}

std::uint32_t ExFatImage::FatEntry(std::uint32_t cluster, std::uint32_t copy)
{
    const std::uint8_t* entry = device.Bytes().data() +
                                std::size_t{fat_offset + copy * fat_length} * layout.sector_size +
                                std::size_t{cluster} * 4;
    return std::uint32_t{entry[0]} | (std::uint32_t{entry[1]} << 8) |
           (std::uint32_t{entry[2]} << 16) | (std::uint32_t{entry[3]} << 24);
}

void ExFatImage::SetFatEntry(std::uint32_t cluster, std::uint32_t value)
{
    for (std::uint32_t copy = 0; copy < layout.fat_count; ++copy)
    {
        Store32(device.Bytes().data() +
                    std::size_t{fat_offset + copy * fat_length} * layout.sector_size +
                    std::size_t{cluster} * 4,
                value);
    }
}

std::span<std::uint8_t> ExFatImage::Cluster(std::uint32_t cluster)
{
    const std::size_t first =
        (std::size_t{heap_offset} + std::size_t{cluster - 2} * layout.sectors_per_cluster) *
        layout.sector_size;
    return device.Bytes().subspan(first, ClusterSize());
}

void ExFatImage::MarkUsed(std::uint32_t cluster)
{
    if (bitmap_cluster >= next_free)
    {
        return;
    }
    const std::uint32_t bit = cluster - 2;
    const std::uint32_t per_cluster = ClusterSize() * 8;
    Cluster(bitmap_cluster + bit / per_cluster)[(bit % per_cluster) / 8] |=
        static_cast<std::uint8_t>(1U << (bit % 8));
}

std::vector<std::uint32_t> ExFatImage::Allocate(std::uint32_t count, bool fragmented,
                                                bool contiguous)
{
    std::vector<std::uint32_t> clusters;
    for (std::uint32_t index = 0; index < count; ++index)
    {
        if (next_free >= cluster_count + 2)
        {
            throw std::runtime_error("exFAT test image is full");
        }
        clusters.push_back(next_free);
        MarkUsed(next_free);
        next_free += fragmented ? 2 : 1;
    }
    if (!contiguous)
    {
        for (std::size_t index = 0; index < clusters.size(); ++index)
        {
            SetFatEntry(clusters[index],
                        index + 1 < clusters.size() ? clusters[index + 1] : EndOfChain);
        }
    }
    return clusters;
}

std::uint8_t* ExFatImage::NextEntry(std::uint32_t directory)
{
    DirectoryInfo& info = directories.at(directory);
    const std::uint32_t per_cluster = ClusterSize() / EntrySize;
    const std::uint32_t slot = info.used++;
    if (slot / per_cluster >= info.clusters.size())
    {
        throw std::runtime_error("exFAT test directory is full");
    }
    return Cluster(info.clusters[slot / per_cluster]).data() +
           std::size_t{slot % per_cluster} * EntrySize;
}

void ExFatImage::SetLabel(std::string_view label)
{
    const std::vector<std::uint16_t> units = Utf16Of(label);
    std::uint8_t* entry = NextEntry(root_cluster);
    entry[0] = 0x83;
    entry[1] = static_cast<std::uint8_t>(units.size());
    for (std::size_t index = 0; index < units.size() && index < 11; ++index)
    {
        Store16(entry + 2 + index * 2, units[index]);
    }
}

void ExFatImage::WriteSet(std::uint32_t directory, std::string_view name, std::uint16_t attributes,
                          std::uint32_t first_cluster, std::uint64_t length,
                          std::uint64_t valid_length, bool contiguous)
{
    const std::vector<std::uint16_t> units = Utf16Of(name);
    const std::size_t names = (units.size() + NameUnitsPerEntry - 1) / NameUnitsPerEntry;
    last_set.clear();
    for (std::size_t index = 0; index < names + 2; ++index)
    {
        last_set.push_back(NextEntry(directory));
    }
    std::uint8_t* file = last_set[0];
    file[0] = 0x85;
    file[1] = static_cast<std::uint8_t>(names + 1);
    Store16(file + 4, attributes);
    // 2024-03-05 06:07:08 local, UTC+1, with 0.5 s extra on the modification time.
    const std::uint32_t stamp =
        ((2024U - 1980) << 25) | (3U << 21) | (5U << 16) | (6U << 11) | (7U << 5) | (8U / 2);
    Store32(file + 8, stamp);
    Store32(file + 12, stamp);
    Store32(file + 16, stamp);
    file[21] = 50;
    file[22] = 0x84;
    file[23] = 0x84;
    file[24] = 0x84;

    std::uint16_t hash = 0;
    for (const std::uint16_t unit : units)
    {
        const std::uint16_t upper = UpcaseOf(unit);
        hash = RotateAdd16(hash, static_cast<std::uint8_t>(upper));
        hash = RotateAdd16(hash, static_cast<std::uint8_t>(upper >> 8));
    }
    std::uint8_t* stream = last_set[1];
    stream[0] = 0xC0;
    stream[1] = static_cast<std::uint8_t>(0x01 | (contiguous ? 0x02 : 0x00));
    stream[3] = static_cast<std::uint8_t>(units.size());
    Store16(stream + 4, hash);
    Store64(stream + 8, valid_length);
    Store32(stream + 20, first_cluster);
    Store64(stream + 24, length);
    for (std::size_t index = 0; index < units.size(); ++index)
    {
        std::uint8_t* entry = last_set[2 + index / NameUnitsPerEntry];
        entry[0] = 0xC1;
        Store16(entry + 2 + (index % NameUnitsPerEntry) * 2, units[index]);
    }
    ResealSet();
}

void ExFatImage::ResealSet()
{
    std::uint16_t checksum = 0;
    for (std::size_t entry = 0; entry < last_set.size(); ++entry)
    {
        for (std::size_t index = 0; index < EntrySize; ++index)
        {
            if (entry != 0 || (index != 2 && index != 3))
            {
                checksum = RotateAdd16(checksum, last_set[entry][index]);
            }
        }
    }
    Store16(last_set[0] + 2, checksum);
}

std::vector<std::uint8_t*> ExFatImage::LastSet() const
{
    return last_set;
}

std::uint32_t ExFatImage::AddFile(std::uint32_t directory, std::string_view name,
                                  const std::string& contents, ExFatFileOptions options)
{
    const std::uint64_t valid = std::min<std::uint64_t>(options.valid_length, contents.size());
    std::vector<std::uint32_t> clusters;
    if (!contents.empty())
    {
        clusters = Allocate(
            static_cast<std::uint32_t>((contents.size() + ClusterSize() - 1) / ClusterSize()),
            options.fragmented && !options.contiguous, options.contiguous);
    }
    for (std::size_t offset = 0; offset < contents.size(); ++offset)
    {
        Cluster(clusters[offset / ClusterSize()])[offset % ClusterSize()] =
            offset < valid ? static_cast<std::uint8_t>(contents[offset]) : 0xAA;
    }
    const std::uint32_t first = clusters.empty() ? 0 : clusters.front();
    WriteSet(directory, name, 0x20, first, contents.size(), valid, options.contiguous);
    return first;
}

std::uint32_t ExFatImage::AddDirectory(std::uint32_t directory, std::string_view name,
                                       std::uint32_t clusters, bool contiguous)
{
    const std::vector<std::uint32_t> taken = Allocate(clusters, false, contiguous);
    const std::uint64_t length = std::uint64_t{clusters} * ClusterSize();
    WriteSet(directory, name, 0x10, taken.front(), length, length, contiguous);
    directories[taken.front()].clusters = taken;
    return taken.front();
}

} // namespace FeatherDisk::Tests
