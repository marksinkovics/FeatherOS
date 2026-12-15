// SPDX-License-Identifier: MIT OR Apache-2.0
#ifndef FEATHERDISK_TESTS_FAT32_IMAGE_H
#define FEATHERDISK_TESTS_FAT32_IMAGE_H

#include "tests/memory_device.h"

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherDisk::Tests
{

// A FAT32 volume without a partition table, built byte by byte so tests need no mkfs tool.
struct Fat32Layout
{
    std::uint32_t sector_size = 512;
    std::uint32_t sectors_per_cluster = 1;
    std::uint32_t sectors = 4096;
    std::uint32_t reserved_sectors = 32;
    std::uint32_t fat_count = 2;
};

class Fat32Image
{
public:
    static constexpr std::uint32_t RootCluster = 2;
    static constexpr std::uint32_t EndOfChain = 0x0FFFFFFF;

    explicit Fat32Image(Fat32Layout image_layout = {});

    MemoryDevice& Device();
    std::span<std::uint8_t> BootSector();
    std::uint32_t ClusterSize() const;
    std::uint32_t ClusterCount() const;
    std::uint32_t FatEntry(std::uint32_t cluster, std::uint32_t copy = 0);
    // In every FAT copy.
    void SetFatEntry(std::uint32_t cluster, std::uint32_t value);
    std::span<std::uint8_t> Cluster(std::uint32_t cluster);
    // Takes free clusters; every second one is skipped when fragmented. Linked into a chain.
    std::vector<std::uint32_t> Allocate(std::uint32_t count, bool fragmented = false);

    // A long-name entry set plus a generated short name; an empty long name writes only the
    // given 11-byte short name. Returns the first cluster (0 for an empty file).
    std::uint32_t AddFile(std::uint32_t directory, std::string_view long_name,
                          const std::string& contents, bool fragmented = false,
                          std::string_view short_name = {});
    std::uint32_t AddDirectory(std::uint32_t directory, std::string_view long_name,
                               std::string_view short_name = {});
    // The raw 32-byte slot a directory's next entry will take, for hand-made entries.
    std::uint8_t* NextEntry(std::uint32_t directory);

private:
    void WriteEntries(std::uint32_t directory, std::string_view long_name,
                      std::array<std::uint8_t, 11> short_name, std::uint8_t attributes,
                      std::uint32_t first_cluster, std::uint32_t size);
    std::array<std::uint8_t, 11> GeneratedShortName();

    Fat32Layout layout;
    MemoryDevice device;
    std::uint32_t fat_sectors;
    std::uint32_t cluster_count;
    std::uint32_t next_free = RootCluster + 1;
    std::uint32_t short_names = 0;
    std::map<std::uint32_t, std::uint32_t> used_entries;
};

} // namespace FeatherDisk::Tests

#endif
