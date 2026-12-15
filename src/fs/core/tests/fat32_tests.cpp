// SPDX-License-Identifier: MIT OR Apache-2.0
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "common/little_endian.h"
#include "fs/fat.h"
#include "fs/partition.h"
#include "tests/fat32_image.h"
#include "tests/filesystem_helpers.h"
#include "tests/memory_device.h"
#include "tests/partition_image.h"

#include <array>
#include <cstring>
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
using FeatherDisk::StoreLittleEndian;
using FeatherDisk::Fat::Fat16Type;
using FeatherDisk::Fat::Fat32Type;
using FeatherDisk::Tests::ErrorOf;
using FeatherDisk::Tests::Fat32Image;
using FeatherDisk::Tests::Fat32Layout;
using FeatherDisk::Tests::List;
using FeatherDisk::Tests::MemoryDevice;
using FeatherDisk::Tests::MountedFilesystem;
using FeatherDisk::Tests::Pattern;
using FeatherDisk::Tests::ReadAll;
using FeatherDisk::Tests::Sorted;
using FeatherDisk::Tests::Value;
using FeatherDisk::Tests::Walk;

constexpr std::uint32_t Root = Fat32Image::RootCluster;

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

TEST_CASE("fat32 probes only FAT32 volumes and mounts them read only", "[fat32]")
{
    Fat32Image image;
    image.AddFile(Root, "note.txt", "hello");
    REQUIRE(Fat32Type().Probe(image.Device()));
    REQUIRE_FALSE(Fat16Type().Probe(image.Device()));
    REQUIRE(ErrorOf(Fat32Type().Mount(image.Device(), {.read_only = false})) == Error::ReadOnly);

    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);
    REQUIRE_FALSE(filesystem->GetCapabilities().writable);
    REQUIRE_FALSE(filesystem->GetCapabilities().case_sensitive);
    REQUIRE(RootNames(*filesystem) == std::vector<std::string>{"note.txt"});
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "note.txt"))) == "hello");

    const NodeId root = filesystem->Root();
    const std::array<std::uint8_t, 3> data = {1, 2, 3};
    REQUIRE(ErrorOf(filesystem->Write(Value(Walk(*filesystem, "note.txt")), 0, data)) ==
            Error::ReadOnly);
    REQUIRE(ErrorOf(filesystem->Create(root, "new", {})) == Error::ReadOnly);
    REQUIRE(ErrorOf(filesystem->MakeDirectory(root, "dir", {})) == Error::ReadOnly);
    REQUIRE_FALSE(filesystem->Remove(root, "note.txt"));
    REQUIRE_FALSE(
        filesystem->Rename(root, "note.txt", root, "other.txt", FeatherDisk::Reserve::Keep));
}

TEST_CASE("fat32 reads long names in UTF-8 and finds them without case", "[fat32]")
{
    Fat32Image image;
    const std::string longest = std::string(251, 'n') + ".txt";
    const std::string hungarian = "árvíztűrő tükörfúrógép.txt";
    const std::string emoji = "photo \xF0\x9F\x93\xB7.jpg";
    image.AddFile(Root, "Hello World.txt", "one");
    image.AddFile(Root, longest, "two");
    image.AddFile(Root, hungarian, "three");
    image.AddFile(Root, emoji, "four");
    image.AddDirectory(Root, "Mixed Case Folder");
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    REQUIRE(RootNames(*filesystem) ==
            Sorted({"Hello World.txt", longest, hungarian, emoji, "Mixed Case Folder/"}));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "HELLO WORLD.TXT"))) == "one");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, longest))) == "two");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, hungarian))) == "three");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, emoji))) == "four");
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "F000001"))) == "one");
    const NodeId folder = Value(Walk(*filesystem, "mixed case folder"));
    REQUIRE(Value(filesystem->GetAttributes(folder)).type == NodeType::Directory);
    REQUIRE(ErrorOf(Walk(*filesystem, "missing")) == Error::NotFound);
}

TEST_CASE("fat32 shows short names with their lowercase flags and escapes", "[fat32]")
{
    Fat32Image image;
    image.AddFile(Root, "", "plain", false, "README  TXT");
    image.AddFile(Root, "", "lower", false, "LOWER   MD");
    image.AddFile(Root, "", "escaped", false, "\x05SC");
    image.AddFile(Root, "", "odd", false, "A*B\x01");
    // The NT flags byte of the second file's entry: lowercase base and extension.
    image.Cluster(Root)[32 + 12] = 0x18;
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    REQUIRE(RootNames(*filesystem) == Sorted({"README.TXT", "lower.md", "_SC", "A*B_"}));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "readme.txt"))) == "plain");
}

TEST_CASE("fat32 skips orphaned long-name entries and the volume label", "[fat32]")
{
    Fat32Image image;
    image.AddFile(Root, "kept name.txt", "kept");
    // A long-name entry whose checksum matches no short entry.
    std::uint8_t* orphan = image.NextEntry(Root);
    orphan[0] = 0x41;
    orphan[11] = 0x0F;
    orphan[13] = 0x99;
    StoreLittleEndian(orphan + 1, std::uint16_t{'Z'});
    image.AddFile(Root, "", "short", false, "SHORT   BIN");
    std::uint8_t* label = image.NextEntry(Root);
    std::memcpy(label, "MY STICK   ", 11);
    label[11] = 0x08;
    std::uint8_t* deleted = image.NextEntry(Root);
    std::memcpy(deleted,
                "\xE5"
                "GONE   TXT",
                11);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    REQUIRE(RootNames(*filesystem) == Sorted({"kept name.txt", "SHORT.BIN"}));
}

TEST_CASE("fat32 labels come from the root directory, else the boot sector", "[fat32]")
{
    Fat32Image image;
    REQUIRE(Fat32Type().Label(image.Device()).View().empty());
    std::memcpy(image.BootSector().data() + 71, "BOOT LABEL ", 11);
    REQUIRE(Fat32Type().Label(image.Device()).View() == "BOOT LABEL");

    image.AddFile(Root, "file.txt", "data");
    std::uint8_t* deleted = image.NextEntry(Root);
    std::memcpy(deleted,
                "\xE5"
                "LD LABEL  ",
                11);
    deleted[11] = 0x08;
    std::uint8_t* label = image.NextEntry(Root);
    std::memcpy(label,
                "MY \xC9"
                "TICK   ",
                11);
    label[11] = 0x08;
    REQUIRE(Fat32Type().Label(image.Device()).View() == "MY _TICK");
    REQUIRE(Fat16Type().Label(image.Device()).View().empty());
}

TEST_CASE("fat32 reads files across clusters and fragmented chains", "[fat32]")
{
    Fat32Image image;
    const std::string contiguous = Pattern(5000);
    const std::string fragmented = Pattern(7000);
    image.AddFile(Root, "contiguous.bin", contiguous);
    image.AddFile(Root, "fragmented.bin", fragmented, true);
    image.AddFile(Root, "empty.txt", "");
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "contiguous.bin"))) == contiguous);
    const NodeId file = Value(Walk(*filesystem, "fragmented.bin"));
    REQUIRE(ReadAll(*filesystem, file) == fragmented);
    REQUIRE(FeatherDisk::Tests::ReadAt(*filesystem, file, 1500, 2000) ==
            fragmented.substr(1500, 2000));
    REQUIRE(FeatherDisk::Tests::ReadAt(*filesystem, file, 6990, 100) == fragmented.substr(6990));
    REQUIRE(FeatherDisk::Tests::ReadAt(*filesystem, file, 9000, 10).empty());
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "empty.txt"))).empty());

    const FeatherDisk::Attributes attributes = Value(filesystem->GetAttributes(file));
    REQUIRE(attributes.size == fragmented.size());
    REQUIRE(attributes.mode == 0444);
    REQUIRE(attributes.modify_time.seconds == 1715953530);
    REQUIRE(Value(filesystem->GetAttributes(filesystem->Root())).mode == 0555);
}

TEST_CASE("fat32 reads 4096-byte sectors and large clusters", "[fat32]")
{
    Fat32Image image({.sector_size = 4096,
                      .sectors_per_cluster = 8,
                      .sectors = 2048,
                      .reserved_sectors = 8,
                      .fat_count = 2});
    const std::string contents = Pattern(300000);
    image.AddFile(Root, "big file.bin", contents, true);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    const NodeId file = Value(Walk(*filesystem, "big file.bin"));
    REQUIRE(ReadAll(*filesystem, file) == contents);
    REQUIRE(FeatherDisk::Tests::ReadAt(*filesystem, file, 40000, 70000) ==
            contents.substr(40000, 70000));
    const auto statistics = Value(filesystem->Statistics());
    REQUIRE(statistics.block_size == 32768);
    REQUIRE(statistics.total_blocks == image.ClusterCount());
}

TEST_CASE("fat32 walks deep directories and directories over many clusters", "[fat32]")
{
    Fat32Image image;
    std::uint32_t directory = Root;
    std::string path;
    for (int level = 0; level < 40; ++level)
    {
        const std::string name = "level " + std::to_string(level);
        directory = image.AddDirectory(directory, name);
        path += (path.empty() ? "" : "/") + name;
    }
    image.AddFile(directory, "bottom.txt", "deep");
    const std::uint32_t crowded = image.AddDirectory(Root, "crowded");
    std::vector<std::string> expected;
    for (int index = 0; index < 150; ++index)
    {
        const std::string name = "a rather long file name number " + std::to_string(index);
        image.AddFile(crowded, name, std::to_string(index));
        expected.push_back(name);
    }
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, path + "/bottom.txt"))) == "deep");
    const NodeId deepest = Value(Walk(*filesystem, path));
    const NodeId parent = Value(Walk(*filesystem, path.substr(0, path.rfind('/'))));
    REQUIRE(Value(filesystem->Lookup(deepest, "..")) == parent);
    REQUIRE(Value(filesystem->Lookup(deepest, ".")) == deepest);
    REQUIRE(Value(filesystem->Lookup(Value(Walk(*filesystem, "level 0")), "..")) ==
            filesystem->Root());

    const NodeId crowded_node = Value(Walk(*filesystem, "crowded"));
    REQUIRE(Sorted(List(*filesystem, crowded_node)) == Sorted(expected));
    REQUIRE(ReadAll(*filesystem, Value(Walk(*filesystem, "crowded/A RATHER LONG FILE NAME "
                                                         "NUMBER 149"))) == "149");
}

TEST_CASE("fat32 counts free clusters, trusting FSInfo only when it fits", "[fat32]")
{
    Fat32Image image;
    image.AddFile(Root, "file", Pattern(2000));
    const std::uint32_t free_clusters = image.ClusterCount() - 5;
    {
        MountedFilesystem filesystem(Fat32Type(), image.Device(), true);
        REQUIRE(Value(filesystem->Statistics()).free_blocks == free_clusters);
    }
    StoreLittleEndian(image.Device().Sector(1).data() + 488, std::uint32_t{100});
    {
        MountedFilesystem filesystem(Fat32Type(), image.Device(), true);
        REQUIRE(Value(filesystem->Statistics()).free_blocks == 100);
    }
    StoreLittleEndian(image.Device().Sector(1).data() + 488, image.ClusterCount() + 1);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);
    REQUIRE(Value(filesystem->Statistics()).free_blocks == free_clusters);
}

TEST_CASE("fat32 fails reads of broken cluster chains", "[fat32]")
{
    const auto value = GENERATE(std::uint32_t{0}, std::uint32_t{1}, std::uint32_t{0x0FFFFFF7},
                                std::uint32_t{0x0FFFFFF0});
    Fat32Image image;
    const std::uint32_t first = image.AddFile(Root, "chain.bin", Pattern(3000));
    image.SetFatEntry(first + 1, value);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    const NodeId file = Value(Walk(*filesystem, "chain.bin"));
    std::array<std::uint8_t, 3000> buffer{};
    REQUIRE(ErrorOf(filesystem->Read(file, 0, buffer)) == Error::Corrupt);
    REQUIRE(ErrorOf(filesystem->Read(file, 2000, buffer)) == Error::Corrupt);
    REQUIRE(Value(filesystem->Read(file, 0, std::span(buffer).first(1024))) == 1024);
}

TEST_CASE("fat32 stops on cluster loops in files and directories", "[fat32]")
{
    Fat32Image image;
    const std::uint32_t first = image.AddFile(Root, "loop.bin", Pattern(2048));
    image.SetFatEntry(first + 3, first);
    // The size claims far more than the chain holds.
    std::uint8_t* entry = image.Cluster(Root).data() + 32;
    StoreLittleEndian(entry + 28, std::uint32_t{0xFFFFFFF0});
    for (int index = 0; index < 14; ++index)
    {
        image.AddFile(Root, "", "", false, "FILL" + std::to_string(index));
    }
    // The root's single cluster, full of entries, now follows itself.
    image.SetFatEntry(Root, Root);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);

    const NodeId file = Value(Walk(*filesystem, "loop.bin"));
    std::array<std::uint8_t, 4096> buffer{};
    REQUIRE(Value(filesystem->Read(file, 0, buffer)) == buffer.size());
    REQUIRE(ErrorOf(filesystem->Read(file, 0xFFFFF000, buffer)) == Error::Corrupt);
    std::size_t total = 0;
    std::uint64_t offset = 0;
    for (int round = 0; round < 10; ++round)
    {
        const Result<std::size_t> read = filesystem->Read(file, offset, buffer);
        if (!read)
        {
            break;
        }
        total += *read;
        offset += *read;
    }
    REQUIRE(total <= 10 * buffer.size());

    REQUIRE(ErrorOf(filesystem->Lookup(filesystem->Root(), "absent")) == Error::Corrupt);
    std::uint64_t cookie = 0;
    FeatherDisk::DirectoryEntry listed{};
    Result<bool> more = true;
    std::size_t count = 0;
    while (more && *more && count < 100000)
    {
        more = filesystem->ReadDirectory(filesystem->Root(), cookie, listed);
        ++count;
    }
    REQUIRE(count < 100000);
    REQUIRE(ErrorOf(more) == Error::Corrupt);
}

TEST_CASE("fat32 refuses truncated images and bad boot sectors", "[fat32]")
{
    Fat32Image image;
    image.AddFile(Root, "file", "data");
    const std::uint32_t sectors = image.Device().SectorCount();
    MemoryDevice truncated(512, sectors - 1);
    std::memcpy(truncated.Bytes().data(), image.Device().Bytes().data(), truncated.Bytes().size());
    REQUIRE_FALSE(Fat32Type().Probe(truncated));
    REQUIRE(ErrorOf(Fat32Type().Mount(truncated, {.read_only = true})) == Error::Unsupported);

    MemoryDevice wrong_sector_size(1024, sectors / 2);
    std::memcpy(wrong_sector_size.Bytes().data(), image.Device().Bytes().data(),
                wrong_sector_size.Bytes().size());
    REQUIRE_FALSE(Fat32Type().Probe(wrong_sector_size));

    const auto field = GENERATE(13, 14, 16, 17, 22, 36, 42, 44, 510);
    Fat32Image broken;
    std::span<std::uint8_t> boot = broken.BootSector();
    switch (field)
    {
    case 13:
        boot[13] = 3;
        break;
    case 14:
        StoreLittleEndian(boot.data() + 14, std::uint16_t{0});
        break;
    case 16:
        boot[16] = 0;
        break;
    case 17:
        StoreLittleEndian(boot.data() + 17, std::uint16_t{512});
        break;
    case 22:
        StoreLittleEndian(boot.data() + 22, std::uint16_t{9});
        break;
    case 36:
        StoreLittleEndian(boot.data() + 36, std::uint32_t{0x40000000});
        break;
    case 42:
        StoreLittleEndian(boot.data() + 42, std::uint16_t{1});
        break;
    case 44:
        StoreLittleEndian(boot.data() + 44, std::uint32_t{0x0FFFFFF0});
        break;
    default:
        boot[510] = 0;
        break;
    }
    REQUIRE_FALSE(Fat32Type().Probe(broken.Device()));
}

TEST_CASE("fat32 fails cleanly when the device fails", "[fat32]")
{
    Fat32Image image;
    const std::uint32_t first = image.AddFile(Root, "file.bin", Pattern(3000), true);
    MountedFilesystem filesystem(Fat32Type(), image.Device(), true);
    const NodeId file = Value(Walk(*filesystem, "file.bin"));
    const auto sector_of = [&](std::uint32_t cluster)
    {
        return static_cast<std::uint64_t>(image.Cluster(cluster).data() -
                                          image.Device().Bytes().data()) /
               512;
    };
    std::array<std::uint8_t, 3000> buffer{};
    image.Device().FailReadsAt(sector_of(first + 2));
    REQUIRE(ErrorOf(filesystem->Read(file, 0, buffer)) == Error::Io);
    image.Device().RestoreReads();
    image.Device().FailReadsAt(sector_of(Root));
    REQUIRE(ErrorOf(filesystem->Lookup(filesystem->Root(), "other")) == Error::Io);
    image.Device().RestoreReads();
    REQUIRE(ReadAll(*filesystem, file) == Pattern(3000));
}

TEST_CASE("fat32 volumes are found in MBR partitions of type 0x0B and 0x0C", "[fat32]")
{
    const auto type = GENERATE(std::uint8_t{0x0B}, std::uint8_t{0x0C});
    MemoryDevice disk(512, 4200);
    FeatherDisk::Tests::SetMbrEntry(disk, 0, type, 100, 4096);
    std::array<FeatherDisk::Partition::Range, 4> ranges{};
    REQUIRE(FeatherDisk::Partition::Find(disk, ranges) == 1);
    REQUIRE(ranges[0].first_sector == 100);
}

TEST_CASE("fat32 survives random damage to its metadata", "[fat32]")
{
    Fat32Image pristine;
    const std::uint32_t folder = pristine.AddDirectory(Root, "folder with a long name");
    const std::uint32_t inner = pristine.AddDirectory(folder, "inner");
    for (int index = 0; index < 20; ++index)
    {
        pristine.AddFile(index % 2 == 0 ? folder : inner, "file " + std::to_string(index),
                         Pattern(300 * index), index % 3 == 0);
    }
    pristine.AddFile(Root, "root file.txt", Pattern(1500));
    const std::vector<std::uint8_t> original(pristine.Device().Bytes().begin(),
                                             pristine.Device().Bytes().end());
    // Boot sector, FSInfo, the first FAT sectors and the directory clusters.
    const std::size_t metadata_end = 32 * 512 + 2 * 512;
    const std::size_t data_start = std::size_t{32 + 2 * 32} * 512;

    std::mt19937 random(1234);
    for (int round = 0; round < 400; ++round)
    {
        std::span<std::uint8_t> bytes = pristine.Device().Bytes();
        std::ranges::copy(original, bytes.begin());
        const int flips = 1 + static_cast<int>(random() % 16);
        for (int flip = 0; flip < flips; ++flip)
        {
            std::size_t at = 0;
            switch (random() % 3)
            {
            case 0:
                at = random() % 512;
                break;
            case 1:
                at = 32 * 512 + random() % (metadata_end - 32 * 512);
                break;
            default:
                at = data_start + random() % (8 * 512);
                break;
            }
            bytes[at] = static_cast<std::uint8_t>(random());
        }
        INFO("round " << round);
        if (!Fat32Type().Probe(pristine.Device()))
        {
            continue;
        }
        REQUIRE(Fat32Type().Label(pristine.Device()).length <= FeatherDisk::MaximumLabelLength);
        Result<Filesystem*> mounted = Fat32Type().Mount(pristine.Device(), {.read_only = true});
        if (!mounted)
        {
            continue;
        }
        std::size_t visited = 0;
        WalkEverything(**mounted, (*mounted)->Root(), 0, visited);
        (void)(*mounted)->Statistics();
        Fat32Type().Discard(**mounted);
    }
}

} // namespace
