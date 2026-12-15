// SPDX-License-Identifier: MIT OR Apache-2.0
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "fs/fat.h"
#include "fs/partition.h"
#include "tests/exfat_image.h"
#include "tests/fat32_image.h"
#include "tests/filesystem_helpers.h"
#include "tests/memory_device.h"
#include "tests/partition_image.h"

#include <algorithm>
#include <array>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace
{

using FeatherDisk::Error;
using FeatherDisk::Filesystem;
using FeatherDisk::NodeId;
using FeatherDisk::NodeType;
using FeatherDisk::Result;
using FeatherDisk::Fat::ExFatType;
using FeatherDisk::Fat::Fat16Type;
using FeatherDisk::Fat::Fat32Type;
using FeatherDisk::Tests::ErrorOf;
using FeatherDisk::Tests::ExFatFileOptions;
using FeatherDisk::Tests::ExFatImage;
using FeatherDisk::Tests::ExFatLayout;
using FeatherDisk::Tests::List;
using FeatherDisk::Tests::MountedFilesystem;
using FeatherDisk::Tests::Pattern;
using FeatherDisk::Tests::ReadAll;
using FeatherDisk::Tests::Sorted;
using FeatherDisk::Tests::Value;
using FeatherDisk::Tests::Walk;

std::vector<std::string> RootNames(Filesystem& filesystem)
{
    return Sorted(List(filesystem, filesystem.Root()));
}

// Lists and reads everything reachable, ignoring errors; corrupt volumes must only fail.
void WalkEverything(Filesystem& filesystem, NodeId directory, int depth, std::size_t& visited)
{
    if (depth > 8 || visited > 4000)
    {
        return;
    }
    std::uint64_t cookie = 0;
    FeatherDisk::DirectoryEntry entry{};
    for (int count = 0; count < 300; ++count)
    {
        const Result<bool> more = filesystem.ReadDirectory(directory, cookie, entry);
        if (!more || !*more)
        {
            return;
        }
        ++visited;
        const std::string_view name(entry.name.data(), entry.name_length);
        const Result<NodeId> found = filesystem.Lookup(directory, name);
        (void)filesystem.GetAttributes(entry.node);
        if (entry.type == NodeType::Directory)
        {
            WalkEverything(filesystem, entry.node, depth + 1, visited);
        }
        else
        {
            std::array<std::uint8_t, 700> buffer{};
            (void)filesystem.Read(entry.node, 0, buffer);
            (void)filesystem.Read(entry.node, 1000, buffer);
            if (found)
            {
                (void)filesystem.Read(*found, 0, buffer);
            }
        }
    }
}

std::uint64_t SectorOf(ExFatImage& image, std::uint32_t cluster, std::uint32_t sector_size = 512)
{
    return static_cast<std::uint64_t>(image.Cluster(cluster).data() -
                                      image.Device().Bytes().data()) /
           sector_size;
}

// Without an end-of-directory entry a scan goes on into the next cluster.
void FillWithDeleted(ExFatImage& image, std::uint32_t cluster)
{
    const std::span<std::uint8_t> bytes = image.Cluster(cluster);
    for (std::size_t offset = 0; offset < bytes.size(); offset += 32)
    {
        if (bytes[offset] == 0)
        {
            bytes[offset] = 0x05;
        }
    }
}

TEST_CASE("exfat probes only exFAT volumes and mounts them read only", "[exfat]")
{
    ExFatImage image;
    image.AddFile(image.RootCluster(), "note.txt", "hello");
    REQUIRE(ExFatType().Probe(image.Device()));
    REQUIRE_FALSE(Fat32Type().Probe(image.Device()));
    REQUIRE_FALSE(Fat16Type().Probe(image.Device()));
    FeatherDisk::Tests::Fat32Image fat32;
    REQUIRE_FALSE(ExFatType().Probe(fat32.Device()));
    REQUIRE(ErrorOf(ExFatType().Mount(image.Device(), {.read_only = false})) == Error::ReadOnly);

    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE_FALSE(filesystem->GetCapabilities().writable);
    REQUIRE_FALSE(filesystem->GetCapabilities().case_sensitive);
    REQUIRE(RootNames(*filesystem) == std::vector<std::string>{"note.txt"});
    const NodeId note = Value(Walk(*filesystem, "note.txt"));
    REQUIRE(ReadAll(*filesystem, note) == "hello");

    const NodeId root = filesystem->Root();
    const std::array<std::uint8_t, 3> data = {1, 2, 3};
    REQUIRE(ErrorOf(filesystem->Write(note, 0, data)) == Error::ReadOnly);
    REQUIRE(ErrorOf(filesystem->Create(root, "new", {})) == Error::ReadOnly);
    REQUIRE(ErrorOf(filesystem->MakeDirectory(root, "dir", {})) == Error::ReadOnly);
    REQUIRE_FALSE(filesystem->Remove(root, "note.txt"));
    REQUIRE_FALSE(
        filesystem->Rename(root, "note.txt", root, "other.txt", FeatherDisk::Reserve::Keep));
}

TEST_CASE("exfat finds UTF-8 names without case through the up-case table", "[exfat]")
{
    const bool compressed = GENERATE(true, false);
    ExFatImage image({.compressed_upcase = compressed});
    const std::uint32_t root = image.RootCluster();
    image.AddFile(root, "été.txt", "summer");
    image.AddFile(root, "Привет", "hi");
    image.AddFile(root, "a name of thirty-one characters", "long");
    image.AddFile(root, std::string(255, 'n'), "max");
    std::string wide;
    for (int index = 0; index < 130; ++index)
    {
        wide += "é";
    }
    image.AddFile(root, wide, "too long in UTF-8");
    image.AddFile(root, "emoji 😀", "smile");

    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    const std::vector<std::string> names = RootNames(*filesystem);
    REQUIRE(std::ranges::find(names, wide) == names.end());
    REQUIRE(std::ranges::find(names, "été.txt") != names.end());
    REQUIRE(std::ranges::find(names, "emoji 😀") != names.end());
    REQUIRE(std::ranges::find(names, std::string(255, 'n')) != names.end());
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "ÉTÉ.TXT"))) == "summer");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "пРИВЕТ"))) == "hi");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "A NAME of thirty-one characters"))) ==
            "long");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "EMOJI 😀"))) == "smile");
    REQUIRE(ErrorOf(Walk(*filesystem, "ete.txt")) == Error::NotFound);
    REQUIRE(ErrorOf(Walk(*filesystem, std::string(256, 'n'))) == Error::NameTooLong);
    REQUIRE(ErrorOf(Walk(*filesystem, "note.txt/x")) == Error::NotFound);
    REQUIRE(ErrorOf(Walk(*filesystem, "été.txt/x")) == Error::NotDirectory);
}

TEST_CASE("exfat labels come from the root volume label entry", "[exfat]")
{
    ExFatImage image;
    REQUIRE(ExFatType().Label(image.Device()).View().empty());
    image.SetLabel("Feather Ü");
    REQUIRE(ExFatType().Label(image.Device()).View() == "Feather Ü");
    REQUIRE(Fat32Type().Label(image.Device()).View().empty());
    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE(RootNames(*filesystem).empty());
}

TEST_CASE("exfat reads chained, fragmented, contiguous and empty files", "[exfat]")
{
    ExFatImage image;
    const std::uint32_t root = image.RootCluster();
    image.AddFile(root, "chained", Pattern(5000));
    image.AddFile(root, "fragmented", Pattern(4000), {.fragmented = true});
    const std::uint32_t contiguous =
        image.AddFile(root, "contiguous", Pattern(3000), {.contiguous = true});
    image.AddFile(root, "empty", "");
    image.AddFile(root, "partly valid", Pattern(1500), {.valid_length = 700});
    REQUIRE(image.FatEntry(contiguous) == 0);

    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "chained"))) == Pattern(5000));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "fragmented"))) == Pattern(4000));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "contiguous"))) == Pattern(3000));
    REQUIRE(FeatherDisk::Tests::ReadAt(*filesystem, Value(Walk(*filesystem, "chained")), 4090,
                                       100) == Pattern(5000).substr(4090, 100));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "empty"))).empty());
    const std::string partly = ReadAll(*filesystem, Value(Walk(*filesystem, "partly valid")));
    REQUIRE(partly == Pattern(700) + std::string(800, '\0'));

    const FeatherDisk::Attributes file =
        Value(filesystem->GetAttributes(Value(Walk(*filesystem, "chained"))));
    REQUIRE(file.type == NodeType::File);
    REQUIRE(file.size == 5000);
    REQUIRE(file.mode == 0444);
    // 2024-03-05 06:07:08.5 at UTC+1.
    REQUIRE(file.modify_time.seconds == 1709615228);
    REQUIRE(file.modify_time.nanoseconds == 500000000);
    const FeatherDisk::Attributes directory = Value(filesystem->GetAttributes(filesystem->Root()));
    REQUIRE(directory.type == NodeType::Directory);
    REQUIRE(directory.mode == 0555);
}

TEST_CASE("exfat reads 4096-byte sectors and large clusters", "[exfat]")
{
    ExFatImage image({.sector_size = 4096, .sectors_per_cluster = 8, .sectors = 2048});
    const std::uint32_t folder = image.AddDirectory(image.RootCluster(), "folder");
    image.AddFile(folder, "big", Pattern(100000), {.fragmented = true});
    image.SetLabel("BIG");
    REQUIRE(ExFatType().Probe(image.Device()));
    REQUIRE(ExFatType().Label(image.Device()).View() == "BIG");
    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "folder/big"))) == Pattern(100000));
    REQUIRE(Value(filesystem->Statistics()).block_size == 32768);
}

TEST_CASE("exfat walks deep and multi-cluster directories and sets across clusters", "[exfat]")
{
    const bool contiguous = GENERATE(false, true);
    ExFatImage image({.root_clusters = 3});
    const std::uint32_t root = image.RootCluster();
    std::uint32_t parent = root;
    for (int depth = 0; depth < 6; ++depth)
    {
        parent = image.AddDirectory(parent, "level " + std::to_string(depth), 1, contiguous);
    }
    image.AddFile(parent, "deep.txt", "bottom");
    // Four entries per set from slot 2 on: the set at slot 14 spans two root clusters.
    for (int index = 0; index < 8; ++index)
    {
        image.AddFile(root, "a file name of 30 characters " + std::to_string(index),
                      std::to_string(index));
    }
    const std::uint32_t wide = image.AddDirectory(root, "wide", 4, contiguous);
    std::vector<std::string> expected;
    for (int index = 0; index < 20; ++index)
    {
        expected.push_back("entry " + std::to_string(index));
        image.AddFile(wide, expected.back(), Pattern(index * 10));
    }

    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE(ReadAll(*filesystem,
                    Value(Walk(*filesystem,
                               "level 0/level 1/level 2/level 3/level 4/level 5/deep.txt"))) ==
            "bottom");
    for (int index = 0; index < 8; ++index)
    {
        REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "a file name of 30 characters " +
                                                                 std::to_string(index)))) ==
                std::to_string(index));
    }
    REQUIRE(RootNames(*filesystem).size() == 10);
    const NodeId wide_node = Value(Walk(*filesystem, "wide"));
    REQUIRE(Sorted(List(*filesystem, wide_node)) == Sorted(expected));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "wide/entry 19"))) == Pattern(190));
    REQUIRE(Value(filesystem->Lookup(wide_node, ".")) == wide_node);
}

TEST_CASE("exfat counts free clusters from the allocation bitmap", "[exfat]")
{
    ExFatImage image;
    image.AddFile(image.RootCluster(), "file", Pattern(2000));
    // Bitmap (2), up-case (1), root (4), file (4).
    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    const FeatherDisk::VolumeStatistics statistics = Value(filesystem->Statistics());
    REQUIRE(statistics.total_blocks == image.ClusterCount());
    REQUIRE(statistics.free_blocks == image.ClusterCount() - 11);
}

TEST_CASE("exfat skips entry sets that fail their checksum", "[exfat]")
{
    ExFatImage image;
    const std::uint32_t root = image.RootCluster();
    image.AddFile(root, "good", "fine");
    image.AddFile(root, "bad", "broken");
    NodeId bad = 0;
    {
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        bad = Value(Walk(*filesystem, "bad"));
    }
    image.LastSet()[2][2] ^= 0x20;
    {
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        REQUIRE(RootNames(*filesystem) == std::vector<std::string>{"good"});
        REQUIRE(ErrorOf(Walk(*filesystem, "bad")) == Error::NotFound);
        REQUIRE(ErrorOf(filesystem->GetAttributes(bad)) == Error::Corrupt);
    }
    image.ResealSet();
    {
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        REQUIRE(RootNames(*filesystem) == std::vector<std::string>{"Bad", "good"});
    }
    image.LastSet()[1][24] = 0xFF;
    image.LastSet()[1][31] = 0x7F;
    image.ResealSet();
    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    REQUIRE(RootNames(*filesystem) == std::vector<std::string>{"good"});
}

TEST_CASE("exfat refuses a damaged up-case table or a missing bitmap", "[exfat]")
{
    ExFatImage image;
    std::uint8_t* bitmap_entry = image.Cluster(image.RootCluster()).data();
    std::uint8_t* upcase_entry = bitmap_entry + 32;
    SECTION("up-case checksum")
    {
        image.Cluster(upcase_entry[20])[20] ^= 1;
    }
    SECTION("up-case length")
    {
        upcase_entry[24] = 3;
    }
    SECTION("no up-case table")
    {
        upcase_entry[0] = 0x02;
    }
    SECTION("no bitmap")
    {
        bitmap_entry[0] = 0x01;
    }
    REQUIRE(ExFatType().Probe(image.Device()));
    REQUIRE(ErrorOf(ExFatType().Mount(image.Device(), {.read_only = true})) == Error::Corrupt);
}

TEST_CASE("exfat falls back to the backup boot region", "[exfat]")
{
    ExFatImage image;
    image.AddFile(image.RootCluster(), "file", "data");
    std::span<std::uint8_t> boot = image.BootRegion();
    SECTION("main checksum wrong")
    {
        boot[11 * 512] ^= 1;
        REQUIRE(ExFatType().Probe(image.Device()));
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "file"))) == "data");
    }
    SECTION("volume flags and percent in use are left out of the checksum")
    {
        boot[106] = 0x02;
        boot[112] = 40;
        boot[12 * 512 + 106] = 0x02;
        REQUIRE(ExFatType().Probe(image.Device()));
    }
    SECTION("both regions wrong")
    {
        boot[11 * 512] ^= 1;
        boot[23 * 512] ^= 1;
        REQUIRE_FALSE(ExFatType().Probe(image.Device()));
        REQUIRE(ExFatType().Label(image.Device()).View().empty());
    }
}

TEST_CASE("exfat refuses bad boot sectors and truncated images", "[exfat]")
{
    ExFatImage image;
    std::span<std::uint8_t> boot = image.BootRegion();
    const auto damage = [&](std::size_t at, std::uint8_t value)
    {
        boot[at] = value;
        boot[12 * 512 + at] = value;
        image.SealBoot();
    };
    SECTION("BPB bytes set")
    {
        damage(20, 1);
    }
    SECTION("sector size differs from the device")
    {
        damage(108, 12);
    }
    SECTION("three FATs")
    {
        damage(110, 3);
    }
    SECTION("revision 2")
    {
        damage(105, 2);
    }
    SECTION("root cluster past the heap")
    {
        damage(99, 0x40);
    }
    SECTION("heap past the volume")
    {
        damage(95, 0x10);
    }
    SECTION("active FAT missing")
    {
        damage(106, 1);
    }
    REQUIRE_FALSE(ExFatType().Probe(image.Device()));

    FeatherDisk::Tests::MemoryDevice truncated(512, 2000);
    std::ranges::copy(image.Device().Bytes().first(2000 * 512), truncated.Bytes().begin());
    REQUIRE_FALSE(ExFatType().Probe(truncated));
}

TEST_CASE("exfat stops on broken chains and loops", "[exfat]")
{
    ExFatImage image({.root_clusters = 2});
    const std::uint32_t root = image.RootCluster();
    const std::uint32_t file = image.AddFile(root, "file", Pattern(3000));
    const std::uint32_t folder = image.AddDirectory(root, "folder", 2);
    image.AddFile(folder, "inner", "x");
    std::array<std::uint8_t, 3000> buffer{};
    const auto read_fails = [&]
    {
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        return ErrorOf(filesystem->Read(Value(Walk(*filesystem, "file")), 0, buffer));
    };
    SECTION("file chain into a free cluster")
    {
        image.SetFatEntry(file + 1, 0);
        REQUIRE(read_fails() == Error::Corrupt);
    }
    SECTION("file chain past the heap")
    {
        image.SetFatEntry(file + 1, image.ClusterCount() + 2);
        REQUIRE(read_fails() == Error::Corrupt);
    }
    SECTION("file chain ends early")
    {
        image.SetFatEntry(file + 2, ExFatImage::EndOfChain);
        REQUIRE(read_fails() == Error::Corrupt);
    }
    SECTION("root directory loop")
    {
        image.SetFatEntry(root + 1, root);
        FillWithDeleted(image, root);
        FillWithDeleted(image, root + 1);
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        REQUIRE(ErrorOf(Walk(*filesystem, "missing")) == Error::Corrupt);
        std::uint64_t cookie = 0;
        FeatherDisk::DirectoryEntry entry{};
        Result<bool> more = true;
        // Each pass lists the entries again, until the walk has gone past every cluster.
        for (int count = 0; count < 20000 && more && *more; ++count)
        {
            more = filesystem->ReadDirectory(filesystem->Root(), cookie, entry);
        }
        REQUIRE(ErrorOf(more) == Error::Corrupt);
    }
    SECTION("subdirectory loop stays within its length")
    {
        image.SetFatEntry(folder + 1, folder);
        MountedFilesystem filesystem(ExFatType(), image.Device(), true);
        REQUIRE(ErrorOf(Walk(*filesystem, "folder/missing")) == Error::NotFound);
    }
}

TEST_CASE("exfat fails cleanly when the device fails", "[exfat]")
{
    ExFatImage image;
    const std::uint32_t first = image.AddFile(image.RootCluster(), "file.bin", Pattern(3000));
    FillWithDeleted(image, image.RootCluster());
    MountedFilesystem filesystem(ExFatType(), image.Device(), true);
    const NodeId file = Value(Walk(*filesystem, "file.bin"));
    std::array<std::uint8_t, 3000> buffer{};
    image.Device().FailReadsAt(SectorOf(image, first + 2));
    REQUIRE(ErrorOf(filesystem->Read(file, 0, buffer)) == Error::Io);
    image.Device().RestoreReads();
    // Past the root sector the driver keeps in its buffer.
    image.Device().FailReadsAt(SectorOf(image, image.RootCluster() + 1));
    REQUIRE(ErrorOf(filesystem->Lookup(filesystem->Root(), "other")) == Error::Io);
    image.Device().RestoreReads();
    REQUIRE(ReadAll(*filesystem, file) == Pattern(3000));
    image.Device().FailReadsFrom(0);
    REQUIRE_FALSE(ExFatType().Probe(image.Device()));
}

TEST_CASE("exfat volumes are found in MBR partitions of type 0x07", "[exfat]")
{
    FeatherDisk::Tests::MemoryDevice disk(512, 4200);
    FeatherDisk::Tests::SetMbrEntry(disk, 0, 0x07, 100, 4096);
    std::array<FeatherDisk::Partition::Range, 4> ranges{};
    REQUIRE(FeatherDisk::Partition::Find(disk, ranges) == 1);
    REQUIRE(ranges[0].first_sector == 100);
}

TEST_CASE("exfat survives random damage to its metadata", "[exfat]")
{
    ExFatImage pristine({.root_clusters = 2});
    const std::uint32_t root = pristine.RootCluster();
    pristine.SetLabel("damaged");
    const std::uint32_t folder = pristine.AddDirectory(root, "folder with a long name", 2);
    const std::uint32_t inner = pristine.AddDirectory(folder, "inner", 2, true);
    for (int index = 0; index < 12; ++index)
    {
        pristine.AddFile(index % 2 == 0 ? folder : inner, "file " + std::to_string(index),
                         Pattern(300 * index),
                         {.fragmented = index % 3 == 0, .contiguous = index % 3 == 1});
    }
    pristine.AddFile(root, "root file.txt", Pattern(1500));
    const std::vector<std::uint8_t> original(pristine.Device().Bytes().begin(),
                                             pristine.Device().Bytes().end());
    const std::size_t fat_start = std::size_t{24} * 512;
    const std::size_t heap_start =
        static_cast<std::size_t>(pristine.Cluster(2).data() - pristine.Device().Bytes().data());

    std::mt19937 random(1234);
    for (int round = 0; round < 400; ++round)
    {
        std::span<std::uint8_t> bytes = pristine.Device().Bytes();
        std::ranges::copy(original, bytes.begin());
        const int flips = 1 + static_cast<int>(random() % 16);
        bool boot = false;
        for (int flip = 0; flip < flips; ++flip)
        {
            std::size_t at = 0;
            switch (random() % 4)
            {
            case 0:
                at = 64 + random() % 64;
                boot = true;
                break;
            case 1:
                at = fat_start + random() % 512;
                break;
            case 2:
                // Bitmap, up-case table and root directory.
                at = heap_start + random() % (5 * 512);
                break;
            default:
                at = heap_start + std::size_t{folder - 2} * 512 + random() % (8 * 512);
                break;
            }
            bytes[at] = static_cast<std::uint8_t>(random());
        }
        if (boot && random() % 2 == 0)
        {
            pristine.SealBoot();
        }
        INFO("round " << round);
        if (!ExFatType().Probe(pristine.Device()))
        {
            continue;
        }
        REQUIRE(ExFatType().Label(pristine.Device()).length <= FeatherDisk::MaximumLabelLength);
        Result<Filesystem*> mounted = ExFatType().Mount(pristine.Device(), {.read_only = true});
        if (!mounted)
        {
            continue;
        }
        std::size_t visited = 0;
        WalkEverything(**mounted, (*mounted)->Root(), 0, visited);
        (void)(*mounted)->Statistics();
        ExFatType().Discard(**mounted);
    }
}

} // namespace
