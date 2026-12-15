// SPDX-License-Identifier: MIT OR Apache-2.0
// FAT32 as mtools, an independent implementation, wrote it in tests/make_fat32_image.sh.
#include <catch2/catch_test_macros.hpp>

#include "fs/fat.h"
#include "tests/filesystem_helpers.h"
#include "tests/memory_device.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#ifdef FEATHERDISK_FAT32_MTOOLS_IMAGE
namespace
{

using FeatherDisk::Fat::Fat16Type;
using FeatherDisk::Fat::Fat32Type;
using FeatherDisk::Tests::List;
using FeatherDisk::Tests::MemoryDevice;
using FeatherDisk::Tests::MountedFilesystem;
using FeatherDisk::Tests::ReadAll;
using FeatherDisk::Tests::Sorted;
using FeatherDisk::Tests::Value;
using FeatherDisk::Tests::Walk;

constexpr std::uint32_t SectorSize = 512;

std::unique_ptr<MemoryDevice> LoadImage()
{
    std::ifstream file(FEATHERDISK_FAT32_MTOOLS_IMAGE, std::ios::binary);
    REQUIRE(file.good());
    const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    REQUIRE(bytes.size() % SectorSize == 0);
    auto device = std::make_unique<MemoryDevice>(SectorSize, bytes.size() / SectorSize);
    std::memcpy(device->Bytes().data(), bytes.data(), bytes.size());
    return device;
}

TEST_CASE("fat32 reads a volume mtools made", "[fat32][mtools]")
{
    const std::unique_ptr<MemoryDevice> device = LoadImage();
    REQUIRE(Fat32Type().Probe(*device));
    REQUIRE_FALSE(Fat16Type().Probe(*device));
    MountedFilesystem filesystem(Fat32Type(), *device, true);

    REQUIRE(Sorted(List(*filesystem, filesystem->Root())) ==
            Sorted({"Read Me First.txt", "big.txt", "docs/", "many/"}));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "read me first.txt"))) ==
            "Long names from mtools work.\n");
    std::string big;
    for (int line = 0; line < 300; ++line)
    {
        char text[64];
        std::snprintf(text, sizeof(text), "line %03d of a file over many clusters\n", line);
        big += text;
    }
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "big.txt"))) == big);
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "docs/archive/Old Plans.txt"))) ==
            "old plans\n");
    std::vector<std::string> many;
    for (int number = 0; number < 40; ++number)
    {
        many.push_back("f" + std::to_string(number) + ".txt");
    }
    REQUIRE(Sorted(List(*filesystem, Value(Walk(*filesystem, "many")))) == Sorted(many));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "many/f39.txt"))) == "file 39\n");
    const auto statistics = Value(filesystem->Statistics());
    REQUIRE(statistics.free_blocks < statistics.total_blocks);
}

} // namespace
#endif
