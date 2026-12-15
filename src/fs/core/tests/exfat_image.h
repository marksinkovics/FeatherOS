// SPDX-License-Identifier: MIT OR Apache-2.0
#ifndef FEATHERDISK_TESTS_EXFAT_IMAGE_H
#define FEATHERDISK_TESTS_EXFAT_IMAGE_H

#include "tests/memory_device.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherDisk::Tests
{

// An exFAT volume without a partition table, built byte by byte so tests need no mkfs tool.
struct ExFatLayout
{
    std::uint32_t sector_size = 512;
    std::uint32_t sectors_per_cluster = 1;
    std::uint32_t sectors = 8192;
    std::uint32_t fat_count = 1;
    std::uint32_t root_clusters = 4;
    bool compressed_upcase = true;
};

struct ExFatFileOptions
{
    bool fragmented = false;
    // NoFatChain: consecutive clusters, with no FAT entries written.
    bool contiguous = false;
    // ValidDataLength when shorter than the contents; the bytes past it are written as 0xAA.
    std::uint64_t valid_length = UINT64_MAX;
};

class ExFatImage
{
public:
    static constexpr std::uint32_t EndOfChain = 0xFFFFFFFF;

    explicit ExFatImage(ExFatLayout image_layout = {});

    MemoryDevice& Device();
    // The main boot region (12 sectors); SealBoot rewrites its checksum sector.
    std::span<std::uint8_t> BootRegion();
    void SealBoot();
    std::uint32_t RootCluster() const;
    std::uint32_t ClusterSize() const;
    std::uint32_t ClusterCount() const;
    std::uint32_t FatEntry(std::uint32_t cluster, std::uint32_t copy = 0);
    // In every FAT copy.
    void SetFatEntry(std::uint32_t cluster, std::uint32_t value);
    std::span<std::uint8_t> Cluster(std::uint32_t cluster);
    // Takes free clusters and marks them in the bitmap; every second one is skipped when
    // fragmented. Linked into a chain unless contiguous.
    std::vector<std::uint32_t> Allocate(std::uint32_t count, bool fragmented = false,
                                        bool contiguous = false);

    void SetLabel(std::string_view label);
    // Returns the first cluster (0 for an empty file).
    std::uint32_t AddFile(std::uint32_t directory, std::string_view name,
                          const std::string& contents, ExFatFileOptions options = {});
    std::uint32_t AddDirectory(std::uint32_t directory, std::string_view name,
                               std::uint32_t clusters = 1, bool contiguous = false);
    // The 32-byte entries of the last set written, for tests that damage them; ResealSet fixes
    // its checksum again.
    std::vector<std::uint8_t*> LastSet() const;
    void ResealSet();

private:
    struct DirectoryInfo
    {
        std::vector<std::uint32_t> clusters;
        std::uint32_t used = 0;
    };

    void WriteBoot();
    void WriteUpcase();
    std::uint8_t* NextEntry(std::uint32_t directory);
    void WriteSet(std::uint32_t directory, std::string_view name, std::uint16_t attributes,
                  std::uint32_t first_cluster, std::uint64_t length, std::uint64_t valid_length,
                  bool contiguous);
    void MarkUsed(std::uint32_t cluster);

    ExFatLayout layout;
    MemoryDevice device;
    std::uint32_t fat_offset = 24;
    std::uint32_t fat_length = 0;
    std::uint32_t heap_offset = 0;
    std::uint32_t cluster_count = 0;
    std::uint32_t bitmap_cluster = 2;
    std::uint32_t root_cluster = 0;
    std::uint32_t next_free = 2;
    std::map<std::uint32_t, DirectoryInfo> directories;
    std::vector<std::uint8_t*> last_set;
};

// The up-case table the builder writes, with its identity runs compressed or not.
std::vector<std::uint16_t> ExFatUpcaseTable(bool compressed);

} // namespace FeatherDisk::Tests

#endif
